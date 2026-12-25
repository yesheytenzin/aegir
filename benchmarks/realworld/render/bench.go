// Ray tracer with a worker pool. See bench.agr.
package main

import (
	"fmt"
	"os"
	"strconv"
)

const (
	workers    = 4
	spanSize   = 16
	spheres    = 48
	maxBounces = 4
	farAway    = 1000000000.0
)

type vec3 struct{ x, y, z float64 }

type sphere struct {
	center vec3
	radius float64
	color  vec3
	mirror float64
}

type span struct {
	start  int
	pixels [spanSize]uint32
}

func (a vec3) add(b vec3) vec3    { return vec3{a.x + b.x, a.y + b.y, a.z + b.z} }
func (a vec3) sub(b vec3) vec3    { return vec3{a.x - b.x, a.y - b.y, a.z - b.z} }
func (a vec3) mul(k float64) vec3 { return vec3{a.x * k, a.y * k, a.z * k} }
func (a vec3) dot(b vec3) float64 { return a.x*b.x + a.y*b.y + a.z*b.z }
func (a vec3) normalize() vec3    { return a.mul(1.0 / squareRoot(a.dot(a))) }

func squareRoot(x float64) float64 {
	if x <= 0.0 {
		return 0.0
	}
	guess := 1.0
	if x > 1.0 {
		guess = x
	}
	for i := 0; i < 64; i++ {
		better := 0.5 * (guess + x/guess)
		if better >= guess {
			break
		}
		guess = better
	}
	return guess
}

func buildScene() []sphere {
	state := uint64(42)
	unit := func() float64 {
		state = state*6364136223846793005 + 1442695040888963407
		return float64((state>>33)%1000000) / 1000000.0
	}
	scene := make([]sphere, spheres)
	for i := range scene {
		s := &scene[i]
		s.radius = 0.3 + unit()*0.5
		s.center.x = float64(i%8)*1.7 - 6.0 + unit()
		s.center.y = s.radius
		s.center.z = float64(i/8)*1.9 + unit()
		s.color.x = 0.2 + unit()*0.8
		s.color.y = 0.2 + unit()*0.8
		s.color.z = 0.2 + unit()*0.8
		s.mirror = unit() * 0.7
	}
	return scene
}

func nearest(scene []sphere, origin, dir vec3) (float64, *sphere) {
	best, found := farAway, (*sphere)(nil)
	for i := range scene {
		s := &scene[i]
		to := s.center.sub(origin)
		middle := to.dot(dir)
		inside := middle*middle - to.dot(to) + s.radius*s.radius
		if inside > 0.0 {
			half := squareRoot(inside)
			distance := middle - half
			if distance < 0.0001 {
				distance = middle + half
			}
			if distance > 0.0001 && distance < best {
				best, found = distance, s
			}
		}
	}
	return best, found
}

func channelByte(v float64) uint32 {
	if v >= 1.0 {
		return 255
	}
	return uint32(v * 255.0)
}

func trace(scene []sphere, origin, dir, light vec3) uint32 {
	sum, weight := vec3{}, 1.0
	for bounce := 0; bounce < maxBounces; bounce++ {
		distance, s := nearest(scene, origin, dir)
		floor := farAway
		if dir.y < -0.0001 {
			floor = -origin.y / dir.y
		}
		if s == nil && floor >= 1000.0 {
			sky := 0.5 * (dir.y + 1.0)
			sum = sum.add(vec3{1.0 - sky*0.5, 1.0 - sky*0.3, 1.0}.mul(weight))
			break
		}
		point, normal, color, mirror := vec3{}, vec3{0.0, 1.0, 0.0}, vec3{0.9, 0.9, 0.9}, 0.1
		if floor < distance {
			point = origin.add(dir.mul(floor))
			square := int64(point.x+1000.0) + int64(point.z+1000.0)
			if square%2 == 0 {
				color = vec3{0.2, 0.3, 0.2}
			}
		} else {
			point = origin.add(dir.mul(distance))
			normal = point.sub(s.center).normalize()
			color, mirror = s.color, s.mirror
		}
		start := point.add(normal.mul(0.001))
		bright := 0.15
		if facing := normal.dot(light); facing > 0.0 {
			if _, shadow := nearest(scene, start, light); shadow == nil {
				bright += 0.85 * facing
			}
		}
		sum = sum.add(color.mul(weight * bright * (1.0 - mirror)))
		weight *= mirror
		if weight < 0.01 {
			break
		}
		dir = dir.add(normal.mul(-2.0 * dir.dot(normal)))
		origin = start
	}
	return channelByte(sum.x)<<16 | channelByte(sum.y)<<8 | channelByte(sum.z)
}

func worker(width, height int, rows <-chan int, spans chan<- span) {
	scene := buildScene()
	light := vec3{-0.5, 0.8, -0.4}.normalize()
	for y := range rows {
		for left := 0; left < width; left += spanSize {
			out := span{start: y*width + left}
			for i := range out.pixels {
				u := (float64(left+i)+0.5)/float64(width) - 0.5
				v := 0.5 - (float64(y)+0.5)/float64(height)
				aim := vec3{u * 1.6, v*0.9 - 0.25, 1.0}
				out.pixels[i] = trace(scene, vec3{0.0, 2.6, -6.0}, aim.normalize(), light)
			}
			spans <- out
		}
	}
}

func main() {
	width := 64
	if len(os.Args) > 1 {
		width, _ = strconv.Atoi(os.Args[1])
	}
	width = width / spanSize * spanSize
	height := width * 9 / 16
	image := make([]uint32, width*height)
	rows, spans := make(chan int, 16), make(chan span, 256)
	for w := 0; w < workers; w++ {
		go worker(width, height, rows, spans)
	}
	go func() {
		for y := 0; y < height; y++ {
			rows <- y
		}
		close(rows)
	}()
	for n := 0; n < width/spanSize*height; n++ {
		s := <-spans
		copy(image[s.start:], s.pixels[:])
	}
	h := uint64(14695981039346656037)
	for _, p := range image {
		h = (h ^ uint64(p)) * 1099511628211
	}
	fmt.Printf("%dx%d workers %d hash %d\n", width, height, workers, h)
	for row := 0; row < 18; row++ {
		line := make([]byte, 64)
		for column := range line {
			p := image[row*height/18*width+column*width/64]
			line[column] = " .:-=+*#%@"[((p>>16)+(p>>8&255)+(p&255))*10/766]
		}
		fmt.Println(string(line))
	}
}
