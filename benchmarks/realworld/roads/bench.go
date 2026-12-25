// Route finder: Dijkstra and A* on a generated road network. See bench.agr.
package main

import (
	"fmt"
	"os"
	"strconv"
)

const infinite = int64(1000000000000)

type rng uint64

func (r *rng) below(n int64) int64 {
	*r = *r*6364136223846793005 + 1442695040888963407
	return int64(*r>>33) % n
}

type road struct{ a, b, cost int32 }

type edge struct{ target, cost int32 }

type graph struct {
	side, nodes int64
	first       []int32
	edges       []edge
}

type entry struct {
	key  int64
	node int32
}

// Written out so that ties pop in the same order everywhere.
type heap []entry

func (h *heap) push(key int64, node int32) {
	*h = append(*h, entry{key, node})
	d := *h
	i := len(d) - 1
	for i > 0 {
		up := (i - 1) / 2
		if d[up].key <= key {
			break
		}
		d[i] = d[up]
		i = up
	}
	d[i] = entry{key, node}
}

func (h *heap) pop() entry {
	d := *h
	n := len(d) - 1
	top, last := d[0], d[n]
	d = d[:n]
	*h = d
	if n == 0 {
		return top
	}
	i := 0
	for {
		child := i*2 + 1
		if child >= n {
			break
		}
		if child+1 < n && d[child+1].key < d[child].key {
			child++
		}
		if last.key <= d[child].key {
			break
		}
		d[i] = d[child]
		i = child
	}
	d[i] = last
	return top
}

func generate(side int64) []road {
	r := rng(5)
	var roads []road
	add := func(a, b, cost int64) { roads = append(roads, road{int32(a), int32(b), int32(cost)}) }
	for y := int64(0); y < side; y++ {
		for x := int64(0); x < side; x++ {
			n := y*side + x
			if x+1 < side && r.below(100) < 88 {
				add(n, n+1, 10+r.below(90))
			}
			if y+1 < side && r.below(100) < 88 {
				add(n, n+side, 10+r.below(90))
			}
		}
	}
	for i := int64(0); i < side; i++ {
		y := r.below(side)
		x := r.below(side)
		length := 1 + r.below(side-x)
		if length < side-x {
			add(y*side+x, y*side+x+length, length*10+5)
		}
	}
	return roads
}

func build(side int64, roads []road) *graph {
	g := &graph{side: side, nodes: side * side}
	g.first = make([]int32, g.nodes+1)
	g.edges = make([]edge, len(roads)*2)
	for _, r := range roads {
		g.first[r.a]++
		g.first[r.b]++
	}
	total := int32(0)
	for i, f := range g.first {
		total += f
		g.first[i] = total
	}
	for i := len(roads) - 1; i >= 0; i-- {
		r := roads[i]
		g.first[r.a]--
		g.edges[g.first[r.a]] = edge{r.b, r.cost}
		g.first[r.b]--
		g.edges[g.first[r.b]] = edge{r.a, r.cost}
	}
	return g
}

func abs(v int64) int64 {
	if v < 0 {
		return -v
	}
	return v
}

func (g *graph) estimate(n, goal int64) int64 {
	if goal < 0 {
		return 0
	}
	return 10 * (abs(n%g.side-goal%g.side) + abs(n/g.side-goal/g.side))
}

func (g *graph) search(source, goal int64, dist []int64, parent []int32) (settled, pushed int64) {
	for i := range dist {
		dist[i] = infinite
		parent[i] = -1
	}
	pushed = 1
	var h heap
	dist[source] = 0
	h.push(g.estimate(source, goal), int32(source))
	for len(h) > 0 {
		top := h.pop()
		n := top.node
		base := dist[n]
		if top.key > base+g.estimate(int64(n), goal) {
			continue
		}
		settled++
		if int64(n) == goal {
			break
		}
		for _, e := range g.edges[g.first[n]:g.first[n+1]] {
			through := base + int64(e.cost)
			if through < dist[e.target] {
				dist[e.target] = through
				parent[e.target] = n
				h.push(through+g.estimate(int64(e.target), goal), e.target)
				pushed++
			}
		}
	}
	return
}

func pathLength(parent []int32, goal int64) int {
	hops := 0
	for n := parent[goal]; n >= 0; n = parent[n] {
		hops++
	}
	return hops
}

func main() {
	side := int64(60)
	if len(os.Args) > 1 {
		side, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	nodes := side * side
	roads := generate(side)
	g := build(side, roads)
	fmt.Println("nodes", nodes, "roads", len(roads))
	dist, parent := make([]int64, nodes), make([]int32, nodes)
	settled, pushed := g.search(0, -1, dist, parent)
	unreachable, farthest, sum := 0, int64(0), uint64(0)
	for i, d := range dist {
		if d == infinite {
			unreachable++
			continue
		}
		sum = sum*31 + uint64(d)
		if d > dist[farthest] {
			farthest = int64(i)
		}
	}
	fmt.Println("dijkstra settled", settled, "pushed", pushed, "unreachable", unreachable, "sum", sum)
	fmt.Println("farthest", farthest, "cost", dist[farthest], "hops", pathLength(parent, farthest))
	r := rng(77)
	for q := 0; q < 8; q++ {
		from := r.below(nodes)
		to := r.below(nodes)
		settled, _ := g.search(from, to, dist, parent)
		if dist[to] == infinite {
			fmt.Printf("route %d to %d: none, settled %d\n", from, to, settled)
		} else {
			fmt.Printf("route %d to %d: cost %d hops %d settled %d\n", from, to, dist[to], pathLength(parent, to), settled)
		}
	}
}
