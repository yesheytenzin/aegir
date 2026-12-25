// SHA-256 and CRC-32 over a generated buffer. See bench.agr.
package main

import (
	"fmt"
	"math/bits"
	"os"
	"strconv"
)

var k = [64]uint32{
	1116352408, 1899447441, 3049323471, 3921009573, 961987163, 1508970993, 2453635748, 2870763221,
	3624381080, 310598401, 607225278, 1426881987, 1925078388, 2162078206, 2614888103, 3248222580,
	3835390401, 4022224774, 264347078, 604807628, 770255983, 1249150122, 1555081692, 1996064986,
	2554220882, 2821834349, 2952996808, 3210313671, 3336571891, 3584528711, 113926993, 338241895,
	666307205, 773529912, 1294757372, 1396182291, 1695183700, 1986661051, 2177026350, 2456956037,
	2730485921, 2820302411, 3259730800, 3345764771, 3516065817, 3600352804, 4094571909, 275423344,
	430227734, 506948616, 659060556, 883997877, 958139571, 1322822218, 1537002063, 1747873779,
	1955562222, 2024104815, 2227730452, 2361852424, 2428436474, 2756734187, 3204031479, 3329325298,
}

func rotr(x uint32, n int) uint32 { return bits.RotateLeft32(x, -n) }

func shaBlock(st *[8]uint32, w *[64]uint32) {
	for i := 16; i < 64; i++ {
		x, y := w[i-15], w[i-2]
		s0 := rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3)
		s1 := rotr(y, 17) ^ rotr(y, 19) ^ (y >> 10)
		w[i] = w[i-16] + s0 + w[i-7] + s1
	}
	a, b, c, d, e, f, g, h := st[0], st[1], st[2], st[3], st[4], st[5], st[6], st[7]
	for i := 0; i < 64; i++ {
		s1 := rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)
		ch := (e & f) ^ (^e & g)
		t1 := h + s1 + ch + k[i] + w[i]
		s0 := rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)
		maj := (a & b) ^ (a & c) ^ (b & c)
		t2 := s0 + maj
		h = g
		g = f
		f = e
		e = d + t1
		d = c
		c = b
		b = a
		a = t1 + t2
	}
	st[0] += a
	st[1] += b
	st[2] += c
	st[3] += d
	st[4] += e
	st[5] += f
	st[6] += g
	st[7] += h
}

func paddedByte(data []byte, total, i int) uint32 {
	n := len(data)
	switch {
	case i < n:
		return uint32(data[i])
	case i == n:
		return 128
	case i < total-8:
		return 0
	}
	return uint32(uint64(n)*8>>(uint(total-1-i)*8)) & 255
}

func sha256(data []byte) [8]uint32 {
	st := [8]uint32{
		1779033703, 3144134277, 1013904242, 2773480762,
		1359893119, 2600822924, 528734635, 1541459225,
	}
	var w [64]uint32
	whole := len(data) / 64 * 64
	for q := 0; q < whole; q += 64 {
		for i := 0; i < 16; i++ {
			p := data[q+i*4 : q+i*4+4]
			w[i] = uint32(p[0])<<24 | uint32(p[1])<<16 | uint32(p[2])<<8 | uint32(p[3])
		}
		shaBlock(&st, &w)
	}
	total := ((len(data)+8)/64 + 1) * 64
	for q := whole; q < total; q += 64 {
		for i := 0; i < 16; i++ {
			word := uint32(0)
			for j := 0; j < 4; j++ {
				word = word<<8 | paddedByte(data, total, q+i*4+j)
			}
			w[i] = word
		}
		shaBlock(&st, &w)
	}
	return st
}

func crc32(table *[256]uint32, data []byte) uint32 {
	c := uint32(0xffffffff)
	for _, b := range data {
		c = table[byte(c)^b] ^ (c >> 8)
	}
	return ^c
}

func main() {
	records := 4
	if len(os.Args) > 1 {
		records, _ = strconv.Atoi(os.Args[1])
	}
	n := records * 4096
	rng := uint64(2024)
	var data []byte
	for i := 0; i < n; i++ {
		rng = rng*6364136223846793005 + 1442695040888963407
		data = append(data, byte(rng>>33))
	}
	var table [256]uint32
	for i := range table {
		c := uint32(i)
		for j := 0; j < 8; j++ {
			if c&1 == 1 {
				c = (c >> 1) ^ 0xedb88320
			} else {
				c >>= 1
			}
		}
		table[i] = c
	}
	for _, d := range sha256(data) {
		fmt.Printf("%08x", d)
	}
	fmt.Printf("\n%08x\n", crc32(&table, data))
	mix := uint32(0)
	for p := 0; p < n; p += 4096 {
		rec := data[p : p+4096]
		mix = (mix * 31) ^ sha256(rec)[0] ^ crc32(&table, rec)
	}
	fmt.Println(mix)
}
