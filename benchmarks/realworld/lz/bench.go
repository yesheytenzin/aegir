// LZ77 compressor with hash chains. See bench.agr.
package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"os"
	"strconv"
)

const (
	hashSize = 32768
	window   = 65535
	minMatch = 4
	maxChain = 32
)

func generate(size int) []byte {
	state := uint64(31)
	below := func(n uint64) int {
		state = state*6364136223846793005 + 1442695040888963407
		return int((state >> 33) % n)
	}
	var letters []byte
	var starts []int
	for w := 0; w < 1024; w++ {
		starts = append(starts, len(letters))
		for n := 3 + below(8); n > 0; n-- {
			letters = append(letters, byte('a'+below(26)))
		}
		letters = append(letters, ' ')
	}
	starts = append(starts, len(letters))
	var out []byte
	for len(out) < size {
		kind := below(100)
		if kind < 2 && len(out) > 1000 {
			from := len(out) - 1 - below(900)
			n := 20 + below(200)
			for i := 0; i < n; i++ {
				out = append(out, out[from+i])
			}
		} else if kind < 4 {
			for i := 0; i < 24; i++ {
				out = append(out, byte(below(256)))
			}
		} else {
			a := below(32)
			word := a * below(32)
			out = append(out, letters[starts[word]:starts[word+1]]...)
		}
	}
	return out
}

func hash4(p []byte) uint32 { return binary.LittleEndian.Uint32(p) * 2654435761 >> 17 }

func putLength(out []byte, extra int) []byte {
	for ; extra >= 255; extra -= 255 {
		out = append(out, 255)
	}
	return append(out, byte(extra))
}

func putSequence(out, literals []byte, offset, length int) []byte {
	extra := 0
	if length > 0 {
		extra = length - minMatch
	}
	high, low := min(len(literals), 15), min(extra, 15)
	out = append(out, byte(high*16+low))
	if high == 15 {
		out = putLength(out, len(literals)-15)
	}
	out = append(out, literals...)
	if length > 0 {
		out = append(out, byte(offset), byte(offset>>8))
		if low == 15 {
			out = putLength(out, extra-15)
		}
	}
	return out
}

func compress(src []byte) []byte {
	var out []byte
	head, prev := make([]int32, hashSize), make([]int32, window+1)
	for i := range head {
		head[i] = -1
	}
	for i := range prev {
		prev[i] = -1
	}
	n := len(src)
	limit := n - minMatch
	anchor, pos := 0, 0
	for pos <= limit {
		candidate := int(head[hash4(src[pos:])])
		best, bestAt := 0, 0
		for tries := maxChain; candidate >= 0 && pos-candidate <= window && tries > 0; tries-- {
			if pos+best < n && src[candidate+best] == src[pos+best] {
				m := 0
				for pos+m < n && src[candidate+m] == src[pos+m] {
					m++
				}
				if m > best {
					best, bestAt = m, candidate
				}
			}
			candidate = int(prev[candidate&window])
		}
		step := 1
		if best >= minMatch {
			out = putSequence(out, src[anchor:pos], pos-bestAt, best)
			step = best
			anchor = pos + best
		}
		for stop := pos + step; pos < stop; pos++ {
			if pos <= limit {
				slot := hash4(src[pos:])
				prev[pos&window] = head[slot]
				head[slot] = int32(pos)
			}
		}
	}
	return putSequence(out, src[anchor:], 0, 0)
}

type reader struct {
	src []byte
	pos int
}

func (r *reader) byte() int {
	b := r.src[r.pos]
	r.pos++
	return int(b)
}

func (r *reader) length(base int) int {
	total := base
	if base == 15 {
		for {
			b := r.byte()
			total += b
			if b != 255 {
				break
			}
		}
	}
	return total
}

func decompress(src []byte) []byte {
	var out []byte
	r := reader{src: src}
	for r.pos < len(src) {
		token := r.byte()
		for n := r.length(token >> 4); n > 0; n-- {
			out = append(out, byte(r.byte()))
		}
		if r.pos >= len(src) {
			break
		}
		offset := r.byte()
		offset += r.byte() << 8
		length := r.length(token&15) + minMatch
		from := len(out) - offset
		for i := 0; i < length; i++ {
			out = append(out, out[from+i])
		}
	}
	return out
}

func fnv(data []byte) uint64 {
	h := uint64(14695981039346656037)
	for _, b := range data {
		h = (h ^ uint64(b)) * 1099511628211
	}
	return h
}

func main() {
	kib := 32
	if len(os.Args) > 1 {
		kib, _ = strconv.Atoi(os.Args[1])
	}
	src := generate(kib * 1024)
	packed := compress(src)
	back := decompress(packed)
	fmt.Println("input", len(src), "packed", len(packed), "hash", fnv(packed))
	fmt.Println("round trip", bytes.Equal(src, back))
}
