// Web server log analyser. See bench.agr.
package main

import (
	"errors"
	"fmt"
	"os"
	"sort"
	"strconv"
)

type rng uint64

func (r *rng) below(n uint64) uint64 {
	*r = *r*6364136223846793005 + 1442695040888963407
	return uint64(*r>>33) % n
}

type entry struct {
	client, method, path        string
	hour, status, bytes, micros int64
}

func makePath(r *rng) string {
	kind := r.below(10)
	switch {
	case kind < 4:
		return fmt.Sprintf("/api/v1/users/%d", r.below(20))
	case kind < 7:
		return fmt.Sprintf("/static/img/banner-%d.png", r.below(25))
	case kind < 9:
		return fmt.Sprintf("/docs/chapter%d/index.html", r.below(12))
	}
	return "/healthz"
}

func makeLine(r *rng) string {
	c := r.below(20)
	client := c*c + r.below(40)
	hour := r.below(24)
	minute := r.below(60)
	method := "GET"
	if r.below(5) == 0 {
		method = "POST"
	}
	path := makePath(r)
	roll := r.below(100)
	status := 200
	switch {
	case roll < 3:
		status = 500
	case roll < 10:
		status = 404
	case roll < 20:
		status = 304
	}
	bytes := r.below(50000)
	micros := 100 + r.below(90000)
	if r.below(500) == 0 {
		return fmt.Sprintf("10.0.%d.%d corrupt line", client/256, client%256)
	}
	return fmt.Sprintf("10.0.%d.%d [2026-05-14T%02d:%02d:00Z] \"%s %s HTTP/1.1\" %d %d %d",
		client/256, client%256, hour, minute, method, path, status, bytes, micros)
}

type cursor struct {
	line string
	pos  int
}

func (c *cursor) takeUntil(stop byte, field string) (string, error) {
	begin := c.pos
	for c.pos < len(c.line) {
		if c.line[c.pos] == stop {
			c.pos++
			return c.line[begin : c.pos-1], nil
		}
		c.pos++
	}
	return "", errors.New(field)
}

func (c *cursor) number(stop byte, field string) (int64, error) {
	text, err := c.takeUntil(stop, field)
	if err != nil {
		return 0, err
	}
	v, err := strconv.ParseInt(text, 10, 64)
	if err != nil {
		return 0, errors.New(field)
	}
	return v, nil
}

func parseLine(line string) (e entry, err error) {
	c := cursor{line: line}
	if e.client, err = c.takeUntil(' ', "client"); err != nil {
		return
	}
	if _, err = c.takeUntil('T', "date"); err != nil {
		return
	}
	if e.hour, err = c.number(':', "hour"); err != nil {
		return
	}
	if _, err = c.takeUntil('"', "time"); err != nil {
		return
	}
	if e.method, err = c.takeUntil(' ', "method"); err != nil {
		return
	}
	if e.path, err = c.takeUntil(' ', "path"); err != nil {
		return
	}
	if _, err = c.takeUntil(' ', "protocol"); err != nil {
		return
	}
	if e.status, err = c.number(' ', "status"); err != nil {
		return
	}
	if e.bytes, err = c.number(' ', "bytes"); err != nil {
		return
	}
	if e.micros, err = strconv.ParseInt(line[c.pos:], 10, 64); err != nil {
		err = errors.New("micros")
	}
	return
}

func printTop(title string, m map[string]int64, limit int) {
	names := make([]string, 0, len(m))
	for name := range m {
		names = append(names, name)
	}
	sort.Slice(names, func(i, j int) bool {
		a, b := names[i], names[j]
		if m[a] != m[b] {
			return m[a] > m[b]
		}
		return a < b
	})
	fmt.Printf("%s (%d)\n", title, len(names))
	for i := 0; i < limit && i < len(names); i++ {
		fmt.Printf("  %12d %s\n", m[names[i]], names[i])
	}
}

func main() {
	count := 2000
	if len(os.Args) > 1 {
		count, _ = strconv.Atoi(os.Args[1])
	}
	r := rng(99)
	var lines []string
	for i := 0; i < count; i++ {
		lines = append(lines, makeLine(&r))
	}
	hits, volume := map[string]int64{}, map[string]int64{}
	clients, rejected := map[string]int64{}, map[string]int64{}
	statuses := map[int64]int64{}
	var hours [24]int64
	var posts, slowest, micros int64
	for _, line := range lines {
		e, err := parseLine(line)
		if err != nil {
			rejected[err.Error()]++
			continue
		}
		hits[e.path]++
		volume[e.path] += e.bytes
		clients[e.client]++
		statuses[e.status]++
		hours[e.hour]++
		micros += e.micros
		slowest = max(slowest, e.micros)
		if e.method == "POST" {
			posts++
		}
	}
	printTop("hits", hits, 8)
	printTop("bytes", volume, 5)
	printTop("clients", clients, 8)
	printTop("rejected", rejected, 5)
	for status := int64(0); status < 600; status++ {
		if n := statuses[status]; n > 0 {
			fmt.Printf("status %d %d\n", status, n)
		}
	}
	peak := 0
	for h := 1; h < 24; h++ {
		if hours[h] > hours[peak] {
			peak = h
		}
	}
	fmt.Printf("posts %d slowest %d total %d peak %d %d\n", posts, slowest, micros, peak, hours[peak])
}
