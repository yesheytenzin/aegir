// HTTP/1.1 request parser, trie router and handlers. See bench.agr.
package main

import (
	"errors"
	"fmt"
	"os"
	"strconv"
	"strings"
)

var (
	errRequestLine = errors.New("bad request line")
	errVersion     = errors.New("version not supported")
	errHeader      = errors.New("bad header")
	errLength      = errors.New("bad length")
	errEscape      = errors.New("bad escape")
)

type header struct{ name, value string }

type request struct {
	method, path, query, body string
	headers                   []header
}

type kind int

const (
	literal kind = iota
	param
	rest
)

type node struct {
	segment  string
	kind     kind
	children []*node
	route    int
}

type reply struct {
	status int
	kind   string
	body   string
}

type rng uint64

func (r *rng) below(n int64) int64 {
	*r = *r*6364136223846793005 + 1442695040888963407
	return int64(*r>>33) % n
}

func makeTarget(r *rng) string {
	id, kind := r.below(5000), int64(0)
	kind = r.below(12)
	switch {
	case kind < 3:
		return fmt.Sprintf("/api/users/%d", id)
	case kind < 5:
		return fmt.Sprintf("/api/users/%d/posts/%d", id, r.below(40))
	case kind < 8:
		escape := "%C3%A9"
		if r.below(30) == 0 {
			escape = "%G1"
		}
		return fmt.Sprintf("/api/search?q=caf%s+number%%20%d&page=%d&sort=asc", escape, id, r.below(9))
	case kind < 10 && id%2 == 0:
		return fmt.Sprintf("/static/css/theme-%d/main.css?v=%d", id%10, id)
	case kind < 10:
		return fmt.Sprintf("/static/js/app.%d.js", id%100)
	case kind == 10:
		return "/health"
	}
	return fmt.Sprintf("/unknown/%d", id)
}

func makeRequest(r *rng) string {
	roll := r.below(100)
	version := "HTTP/1.1"
	if roll == 0 {
		version = "HTTP/3"
	}
	host := "Host: shop.example.com\r\nUser-Agent: load/1.0 (x86_64)\r\nAccept: */*\r\n"
	if roll == 1 {
		host = "Host shop.example.com\r\n"
	}
	if roll < 20 {
		order := fmt.Sprintf("sku=A-%d&qty=%d&note=gift", r.below(900), r.below(12))
		if roll < 4 {
			order = "sku=missing"
		}
		length := len(order)
		if roll == 5 {
			length += 7
		}
		return fmt.Sprintf("POST /api/orders %s\r\n%scontent-length: %d\r\n\r\n%s", version, host, length, order)
	}
	cookie, tag := "", ""
	if roll%3 == 0 {
		cookie = fmt.Sprintf("Cookie: theme=dark; session=s%d\r\n", r.below(10000))
	}
	if roll < 26 {
		return fmt.Sprintf("DELETE /api/users/%d %s\r\n%s%s\r\n", r.below(5000), version, host, cookie)
	}
	if roll == 26 {
		return fmt.Sprintf("GET\r\n%s\r\n", host)
	}
	if roll%5 == 0 {
		tag = fmt.Sprintf("If-None-Match: \"%d\"\r\n", roll)
	}
	return fmt.Sprintf("GET %s %s\r\n%s%s%s\r\n", makeTarget(r), version, host, tag, cookie)
}

func (r *request) parse(text string) error {
	line, text, ok := strings.Cut(text, "\r\n")
	if !ok {
		return errRequestLine
	}
	method, line, _ := strings.Cut(line, " ")
	target, version, ok := strings.Cut(line, " ")
	if !ok || method == "" || !strings.HasPrefix(target, "/") {
		return errRequestLine
	}
	if version != "HTTP/1.1" {
		return errVersion
	}
	r.method = method
	r.path, r.query, _ = strings.Cut(target, "?")
	r.headers = r.headers[:0]
	for {
		line, text, ok = strings.Cut(text, "\r\n")
		if !ok {
			return errHeader
		}
		if line == "" {
			break
		}
		name, value, ok := strings.Cut(line, ":")
		if !ok || name == "" {
			return errHeader
		}
		r.headers = append(r.headers, header{name, strings.TrimSpace(value)})
	}
	length := 0
	if value, ok := r.header("Content-Length"); ok {
		var err error
		if length, err = strconv.Atoi(value); err != nil {
			return errLength
		}
	}
	if length != len(text) {
		return errLength
	}
	r.body = text
	return nil
}

func (r *request) header(name string) (string, bool) {
	for _, h := range r.headers {
		if strings.EqualFold(h.name, name) {
			return h.value, true
		}
	}
	return "", false
}

func formValue(form, key string) string {
	for form != "" {
		var pair string
		pair, form, _ = strings.Cut(form, "&")
		if k, v, ok := strings.Cut(pair, "="); ok && k == key {
			return v
		}
	}
	return ""
}

func hexDigit(c byte) int64 {
	switch {
	case c >= '0' && c <= '9':
		return int64(c - '0')
	case c >= 'a' && c <= 'f':
		return int64(c-'a') + 10
	case c >= 'A' && c <= 'F':
		return int64(c-'A') + 10
	}
	return -1
}

func decodedSum(s string) (int64, error) {
	sum := int64(0)
	for i := 0; i < len(s); i++ {
		c := int64(s[i])
		if c == '+' {
			c = ' '
		} else if c == '%' {
			if i+2 >= len(s) {
				return 0, errEscape
			}
			high, low := hexDigit(s[i+1]), hexDigit(s[i+2])
			if high < 0 || low < 0 {
				return 0, errEscape
			}
			c = high*16 + low
			i += 2
		}
		sum = (sum*33 + c) % 1000003
	}
	return sum, nil
}

func (n *node) child(segment string) *node {
	for _, c := range n.children {
		if c.segment == segment {
			return c
		}
	}
	c := &node{segment: segment, route: -1}
	if strings.HasPrefix(segment, ":") {
		c.kind = param
	} else if strings.HasPrefix(segment, "*") {
		c.kind = rest
	}
	n.children = append(n.children, c)
	return c
}

func (n *node) add(method, path string, route int) {
	n = n.child(method)
	for _, segment := range strings.Split(path[1:], "/") {
		n = n.child(segment)
	}
	n.route = route
}

func (n *node) find(path string, more bool, params *[]string) int {
	if !more {
		return n.route
	}
	segment, next, more := strings.Cut(path, "/")
	for _, c := range n.children {
		if c.kind == rest {
			*params = append(*params, path)
			return c.route
		}
		if c.kind == param || c.segment == segment {
			saved := len(*params)
			if c.kind == param {
				*params = append(*params, segment)
			}
			if route := c.find(next, more, params); route >= 0 {
				return route
			}
			*params = (*params)[:saved]
		}
	}
	return -1
}

func (n *node) lookup(r *request, params *[]string) int {
	*params = (*params)[:0]
	for _, c := range n.children {
		if c.segment == r.method {
			return c.find(r.path[1:], true, params)
		}
	}
	return -1
}

func json(status int, body string) reply { return reply{status, "application/json", body} }

func reject(err error) reply {
	status := 400
	if err == errVersion {
		status = 505
	}
	return json(status, fmt.Sprintf(`{"error":"%s"}`, err))
}

func contentType(path string) string {
	switch {
	case strings.HasSuffix(path, ".css"):
		return "text/css"
	case strings.HasSuffix(path, ".js"):
		return "text/javascript"
	}
	return "application/octet-stream"
}

func number(params []string, i int) int64 {
	if i < len(params) {
		if v, err := strconv.ParseInt(params[i], 10, 64); err == nil {
			return v
		}
	}
	return -1
}

func handle(route int, r *request, params []string) reply {
	id := number(params, 0)
	switch route {
	case 0:
		return json(200, `{"status":"ok"}`)
	case 1:
		if id%7 == 0 {
			return json(404, `{"error":"no such user"}`)
		}
		return json(200, fmt.Sprintf(`{"id":%d,"name":"user-%d","active":%t}`, id, id*31%977, id%2 == 0))
	case 2:
		post := number(params, 1)
		return json(200, fmt.Sprintf(`{"user":%d,"post":%d,"likes":%d}`, id, post, id*post%113))
	case 3:
		if cookie, _ := r.header("cookie"); !strings.Contains(cookie, "session=") {
			return json(401, `{"error":"sign in first"}`)
		}
		return json(204, "")
	case 4:
		quantity, _ := strconv.ParseInt(formValue(r.body, "qty"), 10, 64)
		sku := formValue(r.body, "sku")
		if quantity < 1 {
			return json(422, fmt.Sprintf(`{"error":"bad quantity","sku":"%s"}`, sku))
		}
		return json(201, fmt.Sprintf(`{"sku":"%s","qty":%d,"total":%d}`, sku, quantity, quantity*1995))
	case 5:
		page, _ := strconv.ParseInt(formValue(r.query, "page"), 10, 64)
		sum, err := decodedSum(formValue(r.query, "q"))
		if err != nil {
			return reject(err)
		}
		return json(200, fmt.Sprintf(`{"page":%d,"hits":%d,"token":"%06x"}`, page, sum%50, sum))
	case 6:
		if _, ok := r.header("if-none-match"); ok {
			return json(304, "")
		}
		return reply{200, contentType(params[0]), fmt.Sprintf("/* %s */", params[0])}
	}
	return json(404, fmt.Sprintf(`{"error":"no route for %s"}`, r.path))
}

func hashText(h uint64, s string) uint64 {
	for i := 0; i < len(s); i++ {
		h = (h ^ uint64(s[i])) * 1099511628211
	}
	return h
}

func main() {
	count := 2000
	if len(os.Args) > 1 {
		count, _ = strconv.Atoi(os.Args[1])
	}
	t := &node{route: -1}
	t.add("GET", "/health", 0)
	t.add("GET", "/api/users/:id", 1)
	t.add("GET", "/api/users/:id/posts/:post", 2)
	t.add("DELETE", "/api/users/:id", 3)
	t.add("POST", "/api/orders", 4)
	t.add("GET", "/api/search", 5)
	t.add("GET", "/static/*file", 6)
	seed := rng(8080)
	var statuses [600]int
	var r request
	var params []string
	h, received, sent := uint64(14695981039346656037), 0, 0
	for i := 0; i < count; i++ {
		text := makeRequest(&seed)
		received += len(text)
		var out reply
		if err := r.parse(text); err != nil {
			out = reject(err)
		} else {
			out = handle(t.lookup(&r, &params), &r, params)
		}
		head := fmt.Sprintf("HTTP/1.1 %d\r\nContent-Type: %s\r\nContent-Length: %d\r\n\r\n", out.status, out.kind, len(out.body))
		h = hashText(hashText(h, head), out.body)
		sent += len(head) + len(out.body)
		statuses[out.status]++
	}
	fmt.Println("received", received, "sent", sent, "hash", h)
	for status, n := range statuses {
		if n > 0 {
			fmt.Println(status, n)
		}
	}
}
