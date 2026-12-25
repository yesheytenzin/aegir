// Order matching engine: price-time priority limit order book. See bench.agr.
package main

import (
	"fmt"
	"os"
	"strconv"
)

const (
	levels = 4096
	none   = -1
)

type order struct {
	price, left, next, prev int32
	buy                     bool
}

type level struct {
	head, tail int32
	depth      int64
}

type book struct {
	bestBid, bestAsk, open, trades, volume, notional int64
	tape                                             uint64
	orders                                           []order
	levels                                           [levels]level
}

type stats struct{ limits, markets, cancels, amends, stale int64 }

type rng uint64

func (r *rng) below(n int64) int64 {
	*r = *r*6364136223846793005 + 1442695040888963407
	return int64(*r>>33) % n
}

func newBook() *book {
	b := &book{bestBid: -1, bestAsk: levels, tape: 14695981039346656037}
	for i := range b.levels {
		b.levels[i] = level{none, none, 0}
	}
	return b
}

func (b *book) rest(buy bool, price int64, quantity int32) {
	id := int32(len(b.orders))
	l := &b.levels[price]
	b.orders = append(b.orders, order{int32(price), quantity, none, l.tail, buy})
	if l.tail == none {
		l.head = id
	} else {
		b.orders[l.tail].next = id
	}
	l.tail = id
	l.depth += int64(quantity)
	b.open++
	if buy {
		b.bestBid = max(b.bestBid, price)
	} else {
		b.bestAsk = min(b.bestAsk, price)
	}
}

func (b *book) remove(id int64) {
	o := &b.orders[id]
	l := &b.levels[o.price]
	if o.prev == none {
		l.head = o.next
	} else {
		b.orders[o.prev].next = o.next
	}
	if o.next == none {
		l.tail = o.prev
	} else {
		b.orders[o.next].prev = o.prev
	}
	l.depth -= int64(o.left)
	o.left = 0
	b.open--
	for o.buy && b.bestBid >= 0 && b.levels[b.bestBid].head == none {
		b.bestBid--
	}
	for !o.buy && b.bestAsk < levels && b.levels[b.bestAsk].head == none {
		b.bestAsk++
	}
}

func (b *book) crosses(buy bool, limit int64) bool {
	if buy {
		return b.bestAsk < levels && b.bestAsk <= limit
	}
	return b.bestBid >= 0 && b.bestBid >= limit
}

func (b *book) match(buy bool, limit int64, quantity int32) int32 {
	for quantity > 0 && b.crosses(buy, limit) {
		price := b.bestBid
		if buy {
			price = b.bestAsk
		}
		maker := b.levels[price].head
		o := &b.orders[maker]
		fill := min(o.left, quantity)
		quantity -= fill
		b.trades++
		b.volume += int64(fill)
		b.notional += int64(fill) * price
		b.tape = (b.tape ^ (uint64(maker)<<24 ^ uint64(price)<<10 ^ uint64(fill))) * 1099511628211
		if fill == o.left {
			b.remove(int64(maker))
		} else {
			o.left -= fill
			b.levels[price].depth -= int64(fill)
		}
	}
	return quantity
}

func (b *book) submit(buy bool, price int64, quantity int32) {
	if unfilled := b.match(buy, price, quantity); unfilled > 0 {
		b.rest(buy, price, unfilled)
	}
}

func (b *book) replay(messages int64) (s stats) {
	r := rng(2024)
	middle := int64(levels / 2)
	for m := int64(0); m < messages; m++ {
		middle += r.below(3) - 1
		middle = max(200, min(levels-200, middle))
		roll := r.below(100)
		buy := r.below(2) == 0
		quantity := 1 + int32(r.below(100))
		offset := r.below(12)
		offset *= r.below(12)
		price, limit := middle+offset-6, int64(0)
		if buy {
			price, limit = middle-offset+6, levels-1
		}
		switch {
		case roll < 50:
			s.limits++
			b.submit(buy, price, quantity)
		case roll < 56:
			s.markets++
			b.match(buy, limit, quantity*3)
		case roll < 60:
			s.markets++
			b.match(buy, price, quantity)
		default:
			id := int64(len(b.orders)) - 1 - r.below(2000)
			if id < 0 || b.orders[id].left == 0 {
				s.stale++
			} else if roll < 90 {
				s.cancels++
				b.remove(id)
			} else {
				s.amends++
				side := b.orders[id].buy
				moved := int64(b.orders[id].price) + r.below(5) - 2
				b.remove(id)
				b.submit(side, moved, quantity)
			}
		}
	}
	return
}

func (b *book) audit() bool {
	seen := int64(0)
	for i := range b.levels {
		l := &b.levels[i]
		total, before := int64(0), int32(none)
		for id := l.head; id != none; id = b.orders[id].next {
			o := &b.orders[id]
			if o.prev != before || int(o.price) != i || o.left <= 0 {
				return false
			}
			total += int64(o.left)
			seen++
			before = id
		}
		if l.tail != before || l.depth != total {
			return false
		}
	}
	return seen == b.open && b.bestBid < b.bestAsk
}

func (b *book) printSide(name string, at, step int64) {
	for shown := 0; at >= 0 && at < levels && shown < 5; at += step {
		if depth := b.levels[at].depth; depth > 0 {
			fmt.Printf("  %s %5d %8d\n", name, at, depth)
			shown++
		}
	}
}

func main() {
	messages := int64(5000)
	if len(os.Args) > 1 {
		messages, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	b := newBook()
	s := b.replay(messages)
	fmt.Println("limits", s.limits, "markets", s.markets, "cancels", s.cancels, "amends", s.amends, "stale", s.stale)
	fmt.Println("trades", b.trades, "volume", b.volume, "notional", b.notional, "tape", b.tape)
	fmt.Println("open", b.open, "audit", b.audit())
	b.printSide("ask", b.bestAsk, 1)
	b.printSide("bid", b.bestBid, -1)
}
