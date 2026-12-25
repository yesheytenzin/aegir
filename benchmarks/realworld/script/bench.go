// Script language: tokenizer, one-pass compiler and stack machine. See bench.agr.
package main

import (
	"errors"
	"fmt"
	"os"
	"strconv"
)

const (
	opPush = iota
	opLoad
	opStore
	opAdd
	opSub
	opMul
	opDiv
	opMod
	opLt
	opLe
	opEq
	opNe
	opJmp
	opJz
	opCall
	opRet
	opPrint
	opGet
	opSet
	opEntry
)

const (
	tEnd = iota
	tInt
	tName
	tOp
)

const (
	stackSize  = 4096
	memorySize = 65536
)

type instr struct {
	op, arg int64
}

type compiler struct {
	src       string
	pos       int
	kind      int
	text      string
	value     int64
	code      []instr
	functions map[string]int64
	locals    map[string]int64
}

func isDigit(c byte) bool { return c >= '0' && c <= '9' }

func isName(c byte) bool {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || isDigit(c)
}

func (c *compiler) peek() byte {
	if c.pos < len(c.src) {
		return c.src[c.pos]
	}
	return 0
}

func (c *compiler) advance() {
	for c.peek() == ' ' || c.peek() == '\n' {
		c.pos++
	}
	begin := c.pos
	ch := c.peek()
	switch {
	case ch == 0:
		c.kind = tEnd
		c.text = "end of script"
		return
	case isDigit(ch):
		c.kind = tInt
		c.value = 0
		for isDigit(c.peek()) {
			c.value = c.value*10 + int64(c.peek()-'0')
			c.pos++
		}
	case isName(ch):
		c.kind = tName
		for isName(c.peek()) {
			c.pos++
		}
	default:
		c.kind = tOp
		c.pos++
		if (ch == '<' || ch == '=' || ch == '!') && c.peek() == '=' {
			c.pos++
		}
	}
	c.text = c.src[begin:c.pos]
}

func (c *compiler) accept(text string) bool {
	if c.kind != tInt && c.text == text {
		c.advance()
		return true
	}
	return false
}

// Compile errors unwind with panic and are recovered in compile.
type compileError struct{ error }

func fail(format string, args ...any) { panic(compileError{fmt.Errorf(format, args...)}) }

func (c *compiler) expect(text string) {
	if !c.accept(text) {
		fail("expected '%s' before '%s' at %d", text, c.text, c.pos)
	}
}

func (c *compiler) expectName() string {
	if c.kind != tName {
		fail("expected a name before '%s' at %d", c.text, c.pos)
	}
	name := c.text
	c.advance()
	return name
}

func (c *compiler) emit(op, arg int64) int {
	c.code = append(c.code, instr{op, arg})
	return len(c.code) - 1
}

func (c *compiler) patch(at int) { c.code[at].arg = int64(len(c.code)) }

func lookup(table map[string]int64, name, what string) int64 {
	v, ok := table[name]
	if !ok {
		fail("unknown %s '%s'", what, name)
	}
	return v
}

func (c *compiler) primary() {
	if c.kind == tInt {
		c.emit(opPush, c.value)
		c.advance()
		return
	}
	if c.accept("(") {
		c.expression()
		c.expect(")")
		return
	}
	name := c.expectName()
	if name == "mem" {
		c.expect("[")
		c.expression()
		c.expect("]")
		c.emit(opGet, 0)
		return
	}
	if c.accept("(") {
		args := int64(0)
		for !c.accept(")") {
			if args > 0 {
				c.expect(",")
			}
			c.expression()
			args++
		}
		c.emit(opCall, lookup(c.functions, name, "function")*16+args)
		return
	}
	c.emit(opLoad, lookup(c.locals, name, "variable"))
}

func (c *compiler) term() {
	c.primary()
	for {
		var op int64
		switch {
		case c.accept("*"):
			op = opMul
		case c.accept("/"):
			op = opDiv
		case c.accept("%"):
			op = opMod
		default:
			return
		}
		c.primary()
		c.emit(op, 0)
	}
}

func (c *compiler) sum() {
	c.term()
	for {
		var op int64
		switch {
		case c.accept("+"):
			op = opAdd
		case c.accept("-"):
			op = opSub
		default:
			return
		}
		c.term()
		c.emit(op, 0)
	}
}

func (c *compiler) expression() {
	c.sum()
	var op int64
	switch {
	case c.accept("<"):
		op = opLt
	case c.accept("<="):
		op = opLe
	case c.accept("=="):
		op = opEq
	case c.accept("!="):
		op = opNe
	default:
		return
	}
	c.sum()
	c.emit(op, 0)
}

func (c *compiler) block() {
	c.expect("{")
	for !c.accept("}") {
		c.statement()
	}
}

func (c *compiler) statement() {
	if c.accept("while") {
		top := len(c.code)
		c.expression()
		exit := c.emit(opJz, 0)
		c.block()
		c.emit(opJmp, int64(top))
		c.patch(exit)
		return
	}
	if c.accept("if") {
		c.expression()
		skip := c.emit(opJz, 0)
		c.block()
		if c.accept("else") {
			done := c.emit(opJmp, 0)
			c.patch(skip)
			c.block()
			c.patch(done)
		} else {
			c.patch(skip)
		}
		return
	}
	if c.accept("return") {
		c.expression()
		c.emit(opRet, 0)
	} else if c.accept("print") {
		c.expression()
		c.emit(opPrint, 0)
	} else {
		name := c.expectName()
		if name == "mem" {
			c.expect("[")
			c.expression()
			c.expect("]")
			c.expect("=")
			c.expression()
			c.emit(opSet, 0)
		} else {
			c.expect("=")
			c.expression()
			if _, ok := c.locals[name]; !ok {
				c.locals[name] = int64(len(c.locals))
			}
			c.emit(opStore, c.locals[name])
		}
	}
	c.expect(";")
}

func (c *compiler) function() {
	c.expect("fn")
	name := c.expectName()
	entry := c.emit(opEntry, 0)
	c.functions[name] = int64(entry)
	clear(c.locals)
	c.expect("(")
	for !c.accept(")") {
		if len(c.locals) > 0 {
			c.expect(",")
		}
		c.locals[c.expectName()] = int64(len(c.locals))
	}
	c.block()
	c.emit(opPush, 0)
	c.emit(opRet, 0)
	c.code[entry].arg = int64(len(c.locals))
}

func compile(src string) (code []instr, entry int64, err error) {
	defer func() {
		if r := recover(); r != nil {
			ce, ok := r.(compileError)
			if !ok {
				panic(r)
			}
			err = ce
		}
	}()
	c := compiler{src: src, functions: map[string]int64{}, locals: map[string]int64{}}
	c.advance()
	for c.kind != tEnd {
		c.function()
	}
	return c.code, lookup(c.functions, "main", "function"), nil
}

func truth(b bool) int64 {
	if b {
		return 1
	}
	return 0
}

func run(code []instr, entry, argument int64, stack, memory []int64) (int64, error) {
	var steps, fp int64
	locals := code[entry].arg
	stack[0] = argument
	stack[locals] = -1
	sp := locals + 3
	pc := entry + 1
	for pc >= 0 {
		op, arg := code[pc].op, code[pc].arg
		pc++
		steps++
		if sp+32 >= stackSize {
			return 0, errors.New("stack overflow")
		}
		switch op {
		case opPush:
			stack[sp] = arg
			sp++
		case opLoad:
			stack[sp] = stack[fp+arg]
			sp++
		case opStore:
			sp--
			stack[fp+arg] = stack[sp]
		case opAdd:
			sp--
			stack[sp-1] += stack[sp]
		case opSub:
			sp--
			stack[sp-1] -= stack[sp]
		case opMul:
			sp--
			stack[sp-1] *= stack[sp]
		case opDiv:
			sp--
			if stack[sp] == 0 {
				return 0, errors.New("division by zero")
			}
			stack[sp-1] /= stack[sp]
		case opMod:
			sp--
			if stack[sp] == 0 {
				return 0, errors.New("division by zero")
			}
			stack[sp-1] %= stack[sp]
		case opLt:
			sp--
			stack[sp-1] = truth(stack[sp-1] < stack[sp])
		case opLe:
			sp--
			stack[sp-1] = truth(stack[sp-1] <= stack[sp])
		case opEq:
			sp--
			stack[sp-1] = truth(stack[sp-1] == stack[sp])
		case opNe:
			sp--
			stack[sp-1] = truth(stack[sp-1] != stack[sp])
		case opJmp:
			pc = arg
		case opJz:
			sp--
			if stack[sp] == 0 {
				pc = arg
			}
		case opCall:
			target, base := arg/16, sp-arg%16
			count := code[target].arg
			if base+count+32 >= stackSize {
				return 0, errors.New("stack overflow")
			}
			stack[base+count] = pc
			stack[base+count+1] = fp
			stack[base+count+2] = locals
			fp = base
			locals = count
			sp = base + count + 3
			pc = target + 1
		case opRet:
			result, link := stack[sp-1], fp+locals
			pc = stack[link]
			stack[fp] = result
			sp = fp + 1
			fp = stack[link+1]
			locals = stack[link+2]
		case opPrint:
			sp--
			fmt.Println(stack[sp])
		case opGet:
			i := stack[sp-1]
			if i < 0 || i >= int64(len(memory)) {
				return 0, fmt.Errorf("address %d out of range", i)
			}
			stack[sp-1] = memory[i]
		case opSet:
			sp -= 2
			i := stack[sp]
			if i < 0 || i >= int64(len(memory)) {
				return 0, fmt.Errorf("address %d out of range", i)
			}
			memory[i] = stack[sp+1]
		default:
			return 0, fmt.Errorf("bad opcode %d", op)
		}
	}
	return steps, nil
}

func execute(src string, argument int64, stack, memory []int64) {
	code, entry, err := compile(src)
	if err == nil {
		var steps int64
		if steps, err = run(code, entry, argument, stack, memory); err == nil {
			// The other versions store an instruction in two slots.
			fmt.Println("code", len(code)*2, "steps", steps)
			return
		}
	}
	fmt.Println("error:", err)
}

const program = `fn collatz(n) {
  steps = 0;
  while n != 1 {
    if n % 2 == 0 { n = n / 2; } else { n = 3 * n + 1; }
    steps = steps + 1;
  }
  return steps;
}
fn fib(n) {
  if n < 2 { return n; }
  return fib(n - 1) + fib(n - 2);
}
fn sieve(limit) {
  i = 0;
  while i < limit { mem[i] = 1; i = i + 1; }
  i = 2;
  count = 0;
  while i < limit {
    if mem[i] == 1 {
      count = count + 1;
      j = i * i;
      while j < limit { mem[j] = 0; j = j + i; }
    }
    i = i + 1;
  }
  return count;
}
fn main(n) {
  best = 0; at = 0; i = 1;
  while i <= n {
    steps = collatz(i);
    if best < steps { best = steps; at = i; }
    i = i + 1;
  }
  print at;
  print best;
  k = 0; total = 0;
  while k < n { total = total + fib(k % 21); k = k + 11; }
  print total;
  print sieve(n * 2);
}
`

func main() {
	n := int64(300)
	if len(os.Args) > 1 {
		n, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	stack, memory := make([]int64, stackSize), make([]int64, memorySize)
	for _, src := range []string{
		program,
		"fn main(n) { return n / (n - n); }",
		"fn f(n) { return f(n + 1); } fn main(n) { return f(n); }",
		"fn main(n) { mem[0 - 1] = n; }",
		"fn main(n) { return x; }",
		"fn main(n) { print (n + 1; }",
		"fn main(n) { while n {",
		"fn helper() { }",
	} {
		execute(src, n, stack, memory)
	}
}
