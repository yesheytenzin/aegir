// Payment pipeline: goroutines connected by bounded channels. See bench.agr.
package main

import (
	"fmt"
	"os"
	"strconv"
)

const (
	accounts = 4096
	shards   = 4
	checkers = 3
	queue    = 256
	rounds   = 24
)

type record struct {
	sequence, from, to, cents int64
	seal                      uint64
}

type payment struct {
	accepted             bool
	from, to, cents, fee int64
}

type entry struct{ account, cents int64 }

type summary struct {
	shard, entries, total, richest int64
	hash                           uint64
}

func sealOf(sequence, from, to, cents int64) uint64 {
	h := 14695981039346656037 ^ uint64(sequence)
	for i := 0; i < rounds; i++ {
		h = (h ^ uint64(from)) * 1099511628211
		h = (h ^ uint64(to)) * 1099511628211
		h = (h ^ uint64(cents)) * 1099511628211
		h ^= h >> 29
	}
	return h
}

func readRecords(payments int64, raw chan<- record) {
	state := uint64(314)
	below := func(n int64) int64 {
		state = state*6364136223846793005 + 1442695040888963407
		return int64(state>>33) % n
	}
	for i := int64(0); i < payments; i++ {
		r := record{sequence: i, from: below(accounts), to: below(accounts), cents: 1 + below(100000)}
		r.seal = sealOf(i, r.from, r.to, r.cents)
		if below(50) == 0 {
			r.seal ^= 1
		}
		raw <- r
	}
	close(raw)
}

func checkRecords(raw <-chan record, checked chan<- payment) {
	for r := range raw {
		seal := sealOf(r.sequence, r.from, r.to, r.cents)
		risky := r.cents > 90000 && seal%16 == 0
		accepted := seal == r.seal && r.from != r.to && !risky
		checked <- payment{accepted, r.from, r.to, r.cents, r.cents/200 + int64(seal%5)}
	}
}

func keepLedger(shard int64, entries <-chan entry, reports chan<- summary) {
	balances := make([]int64, accounts/shards)
	s := summary{shard: shard, hash: 14695981039346656037}
	for e := range entries {
		balances[e.account/shards] += e.cents
		s.entries++
	}
	best := int64(0)
	for i, b := range balances {
		s.total += b
		s.hash = (s.hash ^ uint64(b)) * 1099511628211
		if i == 0 || b > best {
			best = b
			s.richest = int64(i)*shards + shard
		}
	}
	reports <- s
}

func main() {
	payments := int64(3000)
	if len(os.Args) > 1 {
		payments, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	raw, checked := make(chan record, queue), make(chan payment, queue)
	reports := make(chan summary, shards)
	var ledgers [shards]chan entry
	go readRecords(payments, raw)
	for i := 0; i < checkers; i++ {
		go checkRecords(raw, checked)
	}
	for i := range ledgers {
		ledgers[i] = make(chan entry, queue)
		go keepLedger(int64(i), ledgers[i], reports)
	}
	rejected, fees := int64(0), int64(0)
	for i := int64(0); i < payments; i++ {
		p := <-checked
		if !p.accepted {
			rejected++
			continue
		}
		fees += p.fee
		ledgers[p.from%shards] <- entry{p.from, -p.cents - p.fee}
		ledgers[p.to%shards] <- entry{p.to, p.cents}
	}
	for _, l := range ledgers {
		close(l)
	}
	fmt.Println("payments", payments, "rejected", rejected, "fees", fees)
	entries, total, mix := int64(0), int64(0), uint64(0)
	for range ledgers {
		s := <-reports
		entries += s.entries
		total += s.total
		mix += (s.hash ^ uint64(s.richest)) * (uint64(s.shard)*2 + 1)
	}
	fmt.Println("entries", entries, "total", total, "balanced", total == -fees, "mix", mix)
}
