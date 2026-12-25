// JSON parser, validator and serializer. See bench.agr.
package main

import (
	"fmt"
	"os"
	"strconv"
	"strings"
)

const (
	kNull = iota
	kFalse
	kTrue
	kNumber
	kString
	kArray
	kObject
)

const maxDepth = 64

type node struct {
	kind, first, next, start, length int32
}

type parser struct {
	src   []byte
	pos   int
	nodes []node
	text  []byte
}

func (p *parser) addNode(kind int32) int32 {
	p.nodes = append(p.nodes, node{kind, -1, -1, int32(len(p.text)), 0})
	return int32(len(p.nodes) - 1)
}

func (p *parser) peek() int {
	if p.pos < len(p.src) {
		return int(p.src[p.pos])
	}
	return -1
}

func (p *parser) skipWs() {
	for {
		c := p.peek()
		if c != ' ' && c != '\n' && c != '\r' && c != '\t' {
			return
		}
		p.pos++
	}
}

func (p *parser) unexpected() error {
	if c := p.peek(); c >= 0 {
		return fmt.Errorf("unexpected byte %d at %d", c, p.pos)
	}
	return fmt.Errorf("unexpected end at %d", p.pos)
}

func (p *parser) word(word string, kind int32) (int32, error) {
	for i := 0; i < len(word); i++ {
		if p.peek() != int(word[i]) {
			return 0, p.unexpected()
		}
		p.pos++
	}
	return p.addNode(kind), nil
}

func isDigit(c int) bool { return c >= '0' && c <= '9' }

func (p *parser) digits() int {
	from := p.pos
	for isDigit(p.peek()) {
		p.pos++
	}
	return p.pos - from
}

func (p *parser) number() (int32, error) {
	begin := p.pos
	bad := func() (int32, error) { return 0, fmt.Errorf("bad number at %d", begin) }
	if p.peek() == '-' {
		p.pos++
	}
	lead := p.peek()
	n := p.digits()
	if n == 0 || (lead == '0' && n > 1) {
		return bad()
	}
	if p.peek() == '.' {
		p.pos++
		if p.digits() == 0 {
			return bad()
		}
	}
	if p.peek() == 'e' || p.peek() == 'E' {
		p.pos++
		if p.peek() == '+' || p.peek() == '-' {
			p.pos++
		}
		if p.digits() == 0 {
			return bad()
		}
	}
	id := p.addNode(kNumber)
	p.text = append(p.text, p.src[begin:p.pos]...)
	p.nodes[id].length = int32(p.pos - begin)
	return id, nil
}

func hexValue(c int) int {
	switch {
	case isDigit(c):
		return c - '0'
	case c >= 'a' && c <= 'f':
		return c - 'a' + 10
	case c >= 'A' && c <= 'F':
		return c - 'A' + 10
	}
	return -1
}

func pushUtf8(out []byte, cp int) []byte {
	switch {
	case cp < 0x80:
		return append(out, byte(cp))
	case cp < 0x800:
		return append(out, byte(0xc0|cp>>6), byte(0x80|cp&63))
	}
	return append(out, byte(0xe0|cp>>12), byte(0x80|cp>>6&63), byte(0x80|cp&63))
}

func (p *parser) escape() error {
	begin := p.pos
	p.pos++
	c := p.peek()
	p.pos++
	plain := 0
	switch c {
	case '"', '\\', '/':
		plain = c
	case 'n':
		plain = 10
	case 't':
		plain = 9
	case 'r':
		plain = 13
	case 'b':
		plain = 8
	case 'f':
		plain = 12
	case 'u':
		for i := 0; i < 4; i++ {
			h := hexValue(p.peek())
			if h < 0 {
				return fmt.Errorf("bad escape at %d", begin)
			}
			plain = plain*16 + h
			p.pos++
		}
	default:
		return fmt.Errorf("bad escape at %d", begin)
	}
	p.text = pushUtf8(p.text, plain)
	return nil
}

func (p *parser) str() (int32, error) {
	if p.peek() != '"' {
		return 0, p.unexpected()
	}
	p.pos++
	id := p.addNode(kString)
	for {
		c := p.peek()
		if c == '"' {
			break
		}
		if c < 32 {
			return 0, p.unexpected()
		}
		if c == '\\' {
			if err := p.escape(); err != nil {
				return 0, err
			}
		} else {
			p.text = append(p.text, byte(c))
			p.pos++
		}
	}
	p.pos++
	p.nodes[id].length = int32(len(p.text)) - p.nodes[id].start
	return id, nil
}

func (p *parser) link(parent, last, child int32) int32 {
	if last < 0 {
		p.nodes[parent].first = child
	} else {
		p.nodes[last].next = child
	}
	return child
}

func (p *parser) array(depth int) (int32, error) {
	id := p.addNode(kArray)
	p.pos++
	p.skipWs()
	if p.peek() == ']' {
		p.pos++
		return id, nil
	}
	last := int32(-1)
	for {
		child, err := p.value(depth + 1)
		if err != nil {
			return 0, err
		}
		last = p.link(id, last, child)
		p.skipWs()
		c := p.peek()
		if c != ',' && c != ']' {
			return 0, p.unexpected()
		}
		p.pos++
		if c == ']' {
			return id, nil
		}
	}
}

func (p *parser) object(depth int) (int32, error) {
	id := p.addNode(kObject)
	p.pos++
	p.skipWs()
	if p.peek() == '}' {
		p.pos++
		return id, nil
	}
	last := int32(-1)
	for {
		p.skipWs()
		key, err := p.str()
		if err != nil {
			return 0, err
		}
		last = p.link(id, last, key)
		p.skipWs()
		if p.peek() != ':' {
			return 0, p.unexpected()
		}
		p.pos++
		value, err := p.value(depth + 1)
		if err != nil {
			return 0, err
		}
		last = p.link(id, last, value)
		p.skipWs()
		c := p.peek()
		if c != ',' && c != '}' {
			return 0, p.unexpected()
		}
		p.pos++
		if c == '}' {
			return id, nil
		}
	}
}

func (p *parser) value(depth int) (int32, error) {
	if depth > maxDepth {
		return 0, fmt.Errorf("nested too deeply at %d", p.pos)
	}
	p.skipWs()
	c := p.peek()
	switch {
	case c == '{':
		return p.object(depth)
	case c == '[':
		return p.array(depth)
	case c == '"':
		return p.str()
	case c == '-' || isDigit(c):
		return p.number()
	case c == 't':
		return p.word("true", kTrue)
	case c == 'f':
		return p.word("false", kFalse)
	case c == 'n':
		return p.word("null", kNull)
	}
	return 0, p.unexpected()
}

func (p *parser) document() (int32, error) {
	root, err := p.value(0)
	if err != nil {
		return 0, err
	}
	p.skipWs()
	if p.pos < len(p.src) {
		return 0, fmt.Errorf("trailing data at %d", p.pos)
	}
	return root, nil
}

func writeString(text, out []byte) []byte {
	const hex = "0123456789abcdef"
	out = append(out, '"')
	for _, c := range text {
		switch {
		case c == '"' || c == '\\':
			out = append(out, '\\', c)
		case c == '\n':
			out = append(out, "\\n"...)
		case c == '\t':
			out = append(out, "\\t"...)
		case c < 32:
			out = append(out, "\\u00"...)
			out = append(out, hex[c>>4], hex[c&15])
		default:
			out = append(out, c)
		}
	}
	return append(out, '"')
}

func (p *parser) write(id int32, out []byte) []byte {
	n := &p.nodes[id]
	switch n.kind {
	case kString:
		return writeString(p.text[n.start:n.start+n.length], out)
	case kNumber:
		return append(out, p.text[n.start:n.start+n.length]...)
	case kArray, kObject:
		object := n.kind == kObject
		open, end := byte('['), byte(']')
		if object {
			open, end = '{', '}'
		}
		out = append(out, open)
		count := 0
		for c := n.first; c >= 0; c = p.nodes[c].next {
			if count > 0 {
				if object && count%2 == 1 {
					out = append(out, ':')
				} else {
					out = append(out, ',')
				}
			}
			out = p.write(c, out)
			count++
		}
		return append(out, end)
	case kTrue:
		return append(out, "true"...)
	case kFalse:
		return append(out, "false"...)
	}
	return append(out, "null"...)
}

func generate(records int) []byte {
	state := uint64(7)
	below := func(n uint64) int64 {
		state = state*6364136223846793005 + 1442695040888963407
		return int64((state >> 33) % n)
	}
	out := []byte("[\n")
	for i := 0; i < records; i++ {
		if i > 0 {
			out = append(out, ",\n"...)
		}
		out = append(out, "  {\"id\": "...)
		out = strconv.AppendInt(out, int64(i), 10)
		out = append(out, ", \"name\": \"user-"...)
		out = strconv.AppendInt(out, below(100000), 10)
		out = append(out, "\", \"bio\": \"likes \\\"tea\\\"\\n\\u00e9t\\u00E9 \\u20ac\\t"...)
		for w := below(8); w > 0; w-- {
			out = append(out, "lorem ipsum "...)
		}
		out = append(out, "\\\\\", \"score\": -"...)
		out = strconv.AppendInt(out, below(1000), 10)
		out = append(out, '.')
		out = strconv.AppendInt(out, below(1000), 10)
		out = append(out, "e-3, \"active\": "...)
		out = append(out, [...]string{"true", "false", "null"}[below(3)]...)
		out = append(out, ", \"tags\": ["...)
		tags := below(5)
		for t := int64(0); t < tags; t++ {
			if t > 0 {
				out = append(out, ", "...)
			}
			out = strconv.AppendInt(out, below(1000000), 10)
		}
		out = append(out, "], \"geo\": {\"lat\": 27.4, \"lon\": {\"deg\": 89, \"min\": []}, \"x\": {}}}"...)
	}
	return append(out, "\n]\n"...)
}

func fnv(data []byte) uint64 {
	h := uint64(14695981039346656037)
	for _, b := range data {
		h = (h ^ uint64(b)) * 1099511628211
	}
	return h
}

func round(src []byte) []byte {
	p := parser{src: src}
	root, err := p.document()
	if err != nil {
		fmt.Println(err)
		return nil
	}
	out := p.write(root, nil)
	fmt.Println("ok nodes", len(p.nodes), "text", len(p.text), "out", len(out), "hash", fnv(out))
	return out
}

func main() {
	records := 100
	if len(os.Args) > 1 {
		records, _ = strconv.Atoi(os.Args[1])
	}
	src := generate(records)
	fmt.Println(len(src))
	once := round(src)
	twice := round(once)
	fmt.Println(fnv(once) == fnv(twice))
	for _, bad := range []string{
		"{\"a\": [1, 2, }", "[1, 2", "[01]", "[1.]", "\"bad \\q\"", "{\"a\" 1}", "[tru]", "[] x",
		strings.Repeat("[", 100),
	} {
		round([]byte(bad))
	}
}
