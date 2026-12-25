// Ordered key-value store: B-tree index plus write-ahead log. See bench.agr.
package main

import (
	"encoding/binary"
	"fmt"
	"os"
	"strconv"
)

const (
	maxKeys  = 31
	fanout   = 32
	record   = 21
	opPut    = 1
	opDelete = 2
)

type node struct {
	count   int
	present [fanout]bool
	keys    [fanout]uint64
	values  [fanout]int64
	kids    [fanout]int32
}

type tree struct {
	nodes []node
	root  int32
	live  int64
}

type scan struct {
	left, seen int64
	sum        uint64
}

func newTree() *tree {
	t := &tree{}
	t.newNode()
	return t
}

func (t *tree) newNode() int32 {
	t.nodes = append(t.nodes, node{})
	n := &t.nodes[len(t.nodes)-1]
	for i := range n.kids {
		n.kids[i] = -1
	}
	return int32(len(t.nodes) - 1)
}

func (n *node) lowerBound(key uint64) int {
	lo, hi := 0, n.count
	for lo < hi {
		mid := (lo + hi) / 2
		if n.keys[mid] < key {
			lo = mid + 1
		} else {
			hi = mid
		}
	}
	return lo
}

// shift opens a gap at i for one more entry.
func (n *node) shift(i int) {
	copy(n.keys[i+1:n.count+1], n.keys[i:n.count])
	copy(n.values[i+1:n.count+1], n.values[i:n.count])
	copy(n.present[i+1:n.count+1], n.present[i:n.count])
	n.count++
}

func (n *node) set(i int, key uint64, value int64, present bool) {
	n.keys[i] = key
	n.values[i] = value
	n.present[i] = present
}

func (t *tree) find(key uint64) (*node, int) {
	id := t.root
	for id >= 0 {
		n := &t.nodes[id]
		i := n.lowerBound(key)
		if i < n.count && n.keys[i] == key {
			if n.present[i] {
				return n, i
			}
			return nil, 0
		}
		id = n.kids[i]
	}
	return nil, 0
}

func (t *tree) splitChild(parent int32, i int) {
	const half = maxKeys / 2
	const moved = maxKeys - half - 1
	rightID := t.newNode()
	p, right := &t.nodes[parent], &t.nodes[rightID]
	left := &t.nodes[p.kids[i]]
	copy(right.keys[:moved], left.keys[half+1:])
	copy(right.values[:moved], left.values[half+1:])
	copy(right.present[:moved], left.present[half+1:])
	copy(right.kids[:moved+1], left.kids[half+1:])
	left.count, right.count = half, moved
	copy(p.kids[i+2:p.count+2], p.kids[i+1:p.count+1])
	p.kids[i+1] = rightID
	p.shift(i)
	p.set(i, left.keys[half], left.values[half], left.present[half])
}

func (t *tree) put(key uint64, value int64) {
	if t.nodes[t.root].count == maxKeys {
		top := t.newNode()
		t.nodes[top].kids[0] = t.root
		t.root = top
		t.splitChild(top, 0)
	}
	id := t.root
	for {
		n := &t.nodes[id]
		i := n.lowerBound(key)
		if i < n.count && n.keys[i] == key {
			if !n.present[i] {
				t.live++
			}
			n.set(i, key, value, true)
			return
		}
		kid := n.kids[i]
		if kid < 0 {
			n.shift(i)
			n.set(i, key, value, true)
			t.live++
			return
		}
		if t.nodes[kid].count == maxKeys {
			t.splitChild(id, i)
		} else {
			id = kid
		}
	}
}

func (t *tree) delete(key uint64) bool {
	n, i := t.find(key)
	if n == nil {
		return false
	}
	n.present[i] = false
	t.live--
	return true
}

func (t *tree) scan(id int32, low uint64, s *scan) {
	n := &t.nodes[id]
	for i := n.lowerBound(low); i <= n.count && s.left > 0; i++ {
		if n.kids[i] >= 0 {
			t.scan(n.kids[i], low, s)
		}
		if i < n.count && s.left > 0 && n.present[i] {
			pair := n.keys[i]*31 + uint64(n.values[i])
			s.sum = (s.sum ^ pair) * 1099511628211
			s.seen++
			s.left--
		}
	}
}

func (t *tree) height() int {
	height := 0
	for id := t.root; id >= 0; id = t.nodes[id].kids[0] {
		height++
	}
	return height
}

func (t *tree) report(name string) {
	all := scan{1000000000, 0, 14695981039346656037}
	t.scan(t.root, 0, &all)
	fmt.Printf("%s: live %d scanned %d nodes %d height %d sum %d\n", name, t.live, all.seen, len(t.nodes), t.height(), all.sum)
}

var crcTable [256]uint32

func crc32(data []byte) uint32 {
	c := ^uint32(0)
	for _, b := range data {
		c = crcTable[byte(c)^b] ^ (c >> 8)
	}
	return ^c
}

func logAppend(log []byte, op byte, key uint64, value int64) []byte {
	begin := len(log)
	log = append(log, op)
	log = binary.LittleEndian.AppendUint64(log, key)
	log = binary.LittleEndian.AppendUint64(log, uint64(value))
	return binary.LittleEndian.AppendUint32(log, crc32(log[begin:]))
}

func recoverLog(log []byte, t *tree) int {
	applied := 0
	for ; len(log) >= record; log = log[record:] {
		if crc32(log[:record-4]) != binary.LittleEndian.Uint32(log[record-4:]) {
			break
		}
		key := binary.LittleEndian.Uint64(log[1:])
		if log[0] == opPut {
			t.put(key, int64(binary.LittleEndian.Uint64(log[9:])))
		} else {
			t.delete(key)
		}
		applied++
	}
	return applied
}

func workload(operations int64, t *tree) []byte {
	state := uint64(1234)
	next := func() uint64 {
		state = state*6364136223846793005 + 1442695040888963407
		return state >> 33
	}
	var log []byte
	keyRange := uint64(operations/2 + 16)
	hits, misses, deleted, sum := 0, 0, 0, uint64(0)
	for i := int64(0); i < operations; i++ {
		roll := next() % 100
		key := next() % keyRange * 11400714819323198485
		switch {
		case roll < 50:
			if n, slot := t.find(key); n != nil {
				hits++
				sum = sum*31 + uint64(n.values[slot])
			} else {
				misses++
			}
		case roll < 85:
			log = logAppend(log, opPut, key, i*7)
			t.put(key, i*7)
		case roll < 95:
			log = logAppend(log, opDelete, key, 0)
			if t.delete(key) {
				deleted++
			}
		default:
			s := scan{50, 0, sum}
			t.scan(t.root, key, &s)
			sum = s.sum + uint64(s.seen)
		}
	}
	fmt.Println("hits", hits, "misses", misses, "deleted", deleted, "sum", sum, "log", len(log))
	return log
}

func recoverStore(name string, log []byte) {
	t := newTree()
	fmt.Print("applied ", recoverLog(log, t), " ")
	t.report(name)
}

func main() {
	operations := int64(4000)
	if len(os.Args) > 1 {
		operations, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	for i := range crcTable {
		c := uint32(i)
		for k := 0; k < 8; k++ {
			if c&1 == 1 {
				c = (c >> 1) ^ 0xedb88320
			} else {
				c >>= 1
			}
		}
		crcTable[i] = c
	}
	t := newTree()
	log := workload(operations, t)
	t.report("store")
	recoverStore("recovered", log)
	log[len(log)/record/2*record+5] ^= 1
	recoverStore("damaged", log)
}
