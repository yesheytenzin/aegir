// SQL-like query engine over an in-memory shop database. See bench.agr.
package main

import (
	"bufio"
	"errors"
	"fmt"
	"os"
	"slices"
	"strconv"
	"strings"
)

type aggregate int

const (
	plain aggregate = iota
	count
	sum
	minimum
	maximum
	average
)

type table struct {
	name  string
	width int
	cells []int64
}

type column struct {
	name          string
	table, offset int
	isText        bool
}

type database struct {
	tables  []table
	columns []column
	words   []string
}

// Expressions are postfix code.
type instruction struct {
	operation int
	operand   int64
}

type item struct {
	kind aggregate
	code []instruction
}

type join struct{ table, left, right int }

type query struct {
	text       string
	db         *database
	items      []item
	joins      []join
	where      []instruction
	group      []instruction
	order      int
	descending bool
	limit      int
}

func (db *database) intern(word string) int64 {
	i := slices.Index(db.words, word)
	if i < 0 {
		i = len(db.words)
		db.words = append(db.words, word)
	}
	return int64(i)
}

func (db *database) addTable(name, columns string, cells []int64) {
	names := strings.Split(columns, ",")
	for offset, c := range names {
		name, isText := strings.CutSuffix(c, "*")
		db.columns = append(db.columns, column{name, len(db.tables), offset, isText})
	}
	db.tables = append(db.tables, table{name, len(names), cells})
}

func newDatabase(orders int64) *database {
	state := uint64(606)
	below := func(n int64) int64 {
		state = state*6364136223846793005 + 1442695040888963407
		return int64(state>>33) % n
	}
	db := &database{}
	customers, products := orders/20+10, int64(500)
	firstRegion := db.intern("north")
	db.intern("south")
	db.intern("east")
	db.intern("west")
	firstSegment := db.intern("retail")
	db.intern("wholesale")
	db.intern("online")
	firstCategory := int64(len(db.words))
	for i := 0; i < 12; i++ {
		db.intern(fmt.Sprintf("category-%d", i))
	}
	var cells []int64
	for i := int64(0); i < orders; i++ {
		cells = append(cells, i, below(customers)*3+1, below(products)*7+5, 1+below(20), 100+below(5000), below(365))
	}
	db.addTable("orders", "o_id,o_customer,o_product,o_qty,o_price,o_day", cells)
	cells = nil
	for i := int64(0); i < customers; i++ {
		cells = append(cells, i*3+1, firstRegion+below(4), firstSegment+below(3), below(10000))
	}
	db.addTable("customers", "c_id,c_region*,c_segment*,c_credit", cells)
	cells = nil
	for i := int64(0); i < products; i++ {
		cells = append(cells, i*7+5, firstCategory+below(12), 50+below(2000))
	}
	db.addTable("products", "p_id,p_category*,p_cost", cells)
	return db
}

func isWord(c byte) bool {
	return c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || c == '_'
}

func (q *query) peek() (string, error) {
	q.text = strings.TrimLeft(q.text, " ")
	s := q.text
	if s == "" {
		return "", nil
	}
	end := 1
	switch c := s[0]; {
	case isWord(c):
		for end < len(s) && isWord(s[end]) {
			end++
		}
	case c == '\'':
		i := strings.IndexByte(s[1:], '\'')
		if i < 0 {
			return "", errors.New("unterminated text")
		}
		end = i + 2
	case (c == '<' || c == '>') && len(s) > 1 && (s[1] == '=' || s[1] == '>'):
		end = 2
	}
	return s[:end], nil
}

func (q *query) take() (string, error) {
	token, err := q.peek()
	q.text = q.text[len(token):]
	return token, err
}

func (q *query) accept(token string) (bool, error) {
	found, err := q.peek()
	if err != nil || found != token {
		return false, err
	}
	q.text = q.text[len(token):]
	return true, nil
}

func (q *query) expect(token string) error {
	ok, err := q.accept(token)
	if ok || err != nil {
		return err
	}
	found, _ := q.peek()
	return fmt.Errorf("expected %s but found '%s'", token, found)
}

func (q *query) table() (int, error) {
	name, err := q.take()
	if err != nil {
		return 0, err
	}
	i := slices.IndexFunc(q.db.tables, func(t table) bool { return t.name == name })
	if i < 0 {
		return 0, fmt.Errorf("unknown table %s", name)
	}
	return i, nil
}

func (q *query) column(name string) (int, error) {
	i := slices.IndexFunc(q.db.columns, func(c column) bool { return c.name == name })
	if i < 0 {
		return 0, fmt.Errorf("unknown column '%s'", name)
	}
	return i, nil
}

func (q *query) operand(code []instruction) ([]instruction, error) {
	token, err := q.take()
	if err != nil {
		return nil, err
	}
	switch {
	case token == "(":
		if code, err = q.expression(code, 1); err != nil {
			return nil, err
		}
		return code, q.expect(")")
	case token == "NOT":
		code, err = q.expression(code, 4)
		return append(code, instruction{14, 0}), err
	case strings.HasPrefix(token, "'"):
		return append(code, instruction{0, int64(slices.Index(q.db.words, token[1:len(token)-1]))}), nil
	}
	if v, err := strconv.ParseInt(token, 10, 64); err == nil {
		return append(code, instruction{0, v}), nil
	}
	c, err := q.column(token)
	return append(code, instruction{1, int64(c)}), err
}

func operator(token string) (operation, precedence int) {
	switch token {
	case "OR":
		return 2, 1
	case "AND":
		return 3, 2
	case "=":
		return 4, 4
	case "<>":
		return 5, 4
	case "<":
		return 6, 4
	case "<=":
		return 7, 4
	case ">":
		return 8, 4
	case ">=":
		return 9, 4
	case "+":
		return 10, 5
	case "-":
		return 11, 5
	case "*":
		return 12, 6
	case "/":
		return 13, 6
	}
	return 0, 0
}

func (q *query) expression(code []instruction, lowest int) ([]instruction, error) {
	code, err := q.operand(code)
	for err == nil {
		var token string
		if token, err = q.peek(); err != nil {
			break
		}
		operation, precedence := operator(token)
		if operation == 0 || precedence < lowest {
			break
		}
		q.take()
		code, err = q.expression(code, precedence+1)
		code = append(code, instruction{operation, 0})
	}
	return code, err
}

func (q *query) item() error {
	token, err := q.peek()
	if err != nil {
		return err
	}
	it := item{kind: aggregate(max(0, slices.Index([]string{"", "COUNT", "SUM", "MIN", "MAX", "AVG"}, token)))}
	if it.kind != plain {
		q.take()
		if err := q.expect("("); err != nil {
			return err
		}
	}
	star := false
	if it.kind == count {
		if star, err = q.accept("*"); err != nil {
			return err
		}
	}
	if !star {
		if it.code, err = q.expression(nil, 1); err != nil {
			return err
		}
	}
	q.items = append(q.items, it)
	if it.kind != plain {
		return q.expect(")")
	}
	return nil
}

func (q *query) number() (int, error) {
	token, err := q.take()
	if err != nil {
		return 0, err
	}
	n, err := strconv.Atoi(token)
	if err != nil {
		return 0, errors.New("expected a number")
	}
	return n, nil
}

func (q *query) join() error {
	t, err := q.table()
	if err != nil {
		return err
	}
	var sides [2]int
	for i, before := range []string{"ON", "="} {
		if err := q.expect(before); err != nil {
			return err
		}
		name, err := q.take()
		if err != nil {
			return err
		}
		if sides[i], err = q.column(name); err != nil {
			return err
		}
	}
	if q.db.columns[sides[0]].table != 0 || q.db.columns[sides[1]].table != t {
		return errors.New("a join must compare an orders column with the new table")
	}
	q.joins = append(q.joins, join{t, sides[0], sides[1]})
	return nil
}

func (q *query) checkColumns(code []instruction) error {
	for _, in := range code {
		if in.operation == 1 {
			c := q.db.columns[in.operand]
			if c.table != 0 && !slices.ContainsFunc(q.joins, func(j join) bool { return j.table == c.table }) {
				return fmt.Errorf("table of %s is not joined", c.name)
			}
		}
	}
	return nil
}

func (q *query) parse() error {
	if err := q.expect("SELECT"); err != nil {
		return err
	}
	for more := true; more; {
		err := q.item()
		if err == nil {
			more, err = q.accept(",")
		}
		if err != nil {
			return err
		}
	}
	if err := q.expect("FROM"); err != nil {
		return err
	}
	if t, err := q.table(); err != nil {
		return err
	} else if t != 0 {
		return errors.New("queries must start from orders")
	}
	for {
		if ok, err := q.accept("JOIN"); err != nil {
			return err
		} else if !ok {
			break
		}
		if err := q.join(); err != nil {
			return err
		}
	}
	ok, err := q.accept("WHERE")
	if ok {
		q.where, err = q.expression(nil, 1)
	}
	if err != nil {
		return err
	}
	if ok, err = q.accept("GROUP"); ok {
		if err = q.expect("BY"); err == nil {
			q.group, err = q.expression(nil, 1)
		}
	}
	if err != nil {
		return err
	}
	if ok, err = q.accept("ORDER"); ok {
		if err = q.expect("BY"); err != nil {
			return err
		}
		if q.order, err = q.number(); err != nil {
			return err
		}
		if q.order < 1 || q.order > len(q.items) {
			return errors.New("ORDER BY position out of range")
		}
		q.descending, err = q.accept("DESC")
	}
	if err != nil {
		return err
	}
	if ok, err = q.accept("LIMIT"); ok {
		q.limit, err = q.number()
	}
	if err != nil {
		return err
	}
	if extra, err := q.peek(); err != nil {
		return err
	} else if extra != "" {
		return fmt.Errorf("unexpected '%s'", extra)
	}
	for _, it := range q.items {
		if err := q.checkColumns(it.code); err != nil {
			return err
		}
	}
	if err := q.checkColumns(q.where); err != nil {
		return err
	}
	return q.checkColumns(q.group)
}

func number(b bool) int64 {
	if b {
		return 1
	}
	return 0
}

// evaluate runs postfix code for the row starting at rows[table].
func evaluate(code []instruction, db *database, rows []int, stack []int64) int64 {
	stack = stack[:0]
	for _, in := range code {
		if in.operation == 0 {
			stack = append(stack, in.operand)
			continue
		}
		if in.operation == 1 {
			c := &db.columns[in.operand]
			stack = append(stack, db.tables[c.table].cells[rows[c.table]+c.offset])
			continue
		}
		top := len(stack) - 1
		b := stack[top]
		if in.operation == 14 {
			stack[top] = number(b == 0)
			continue
		}
		stack = stack[:top]
		a := &stack[top-1]
		switch in.operation {
		case 2:
			*a = number(*a != 0 || b != 0)
		case 3:
			*a = number(*a != 0 && b != 0)
		case 4:
			*a = number(*a == b)
		case 5:
			*a = number(*a != b)
		case 6:
			*a = number(*a < b)
		case 7:
			*a = number(*a <= b)
		case 8:
			*a = number(*a > b)
		case 9:
			*a = number(*a >= b)
		case 10:
			*a += b
		case 11:
			*a -= b
		case 12:
			*a *= b
		case 13:
			*a /= b
		}
	}
	return stack[0]
}

type slot struct{ key, value int64 }

// hashTable uses open addressing and doubles when half full.
type hashTable struct {
	slots []slot
	used  int
}

func newHashTable(capacity int) *hashTable {
	h := &hashTable{slots: make([]slot, capacity)}
	for i := range h.slots {
		h.slots[i].value = -1
	}
	return h
}

func (h *hashTable) slot(key int64) *slot {
	i := int((uint64(key) * 11400714819323198485 >> 32) % uint64(len(h.slots)))
	for h.slots[i].value >= 0 && h.slots[i].key != key {
		i++
		if i == len(h.slots) {
			i = 0
		}
	}
	return &h.slots[i]
}

func (h *hashTable) insert(key, value int64) {
	if h.used*2 >= len(h.slots) {
		old := h.slots
		*h = *newHashTable(len(old) * 2)
		for _, s := range old {
			if s.value >= 0 {
				h.insert(s.key, s.value)
			}
		}
	}
	*h.slot(key) = slot{key, value}
	h.used++
}

func sortRows(output []int64, width, column int, descending bool, order []int) []int {
	n := len(order)
	spare := make([]int, 0, n)
	for run := 1; run < n; run *= 2 {
		spare = spare[:0]
		for left := 0; left < n; left += run * 2 {
			middle, end := min(left+run, n), min(left+run*2, n)
			a, b := left, middle
			for a < middle || b < end {
				fromLeft := b >= end
				if a < middle && b < end {
					x, y := output[order[a]*width+column], output[order[b]*width+column]
					fromLeft = x <= y
					if descending {
						fromLeft = x >= y
					}
				}
				if fromLeft {
					spare = append(spare, order[a])
					a++
				} else {
					spare = append(spare, order[b])
					b++
				}
			}
		}
		order, spare = spare, order
	}
	return order
}

func (q *query) execute(out *bufio.Writer) {
	db, width := q.db, len(q.items)
	grouped := q.group != nil || slices.ContainsFunc(q.items, func(it item) bool { return it.kind != plain })
	joins, groups := newHashTable(64), newHashTable(64)
	var output, counts []int64
	var order []int
	stack := make([]int64, 0, 64)
	rows := make([]int, len(db.tables))
	for j, join := range q.joins {
		t := &db.tables[join.table]
		offset := db.columns[join.right].offset
		for start := 0; start < len(t.cells); start += t.width {
			joins.insert(t.cells[start+offset]*8+int64(j), int64(start))
		}
	}
	orders := &db.tables[0]
scan:
	for start := 0; start < len(orders.cells); start += orders.width {
		rows[0] = start
		for j, join := range q.joins {
			key := orders.cells[start+db.columns[join.left].offset]
			found := joins.slot(key*8 + int64(j)).value
			if found < 0 {
				continue scan
			}
			rows[join.table] = int(found)
		}
		if q.where != nil && evaluate(q.where, db, rows, stack) == 0 {
			continue
		}
		group := len(counts)
		if grouped {
			key := int64(0)
			if q.group != nil {
				key = evaluate(q.group, db, rows, stack)
			}
			if known := groups.slot(key).value; known >= 0 {
				group = int(known)
			} else {
				groups.insert(key, int64(group))
			}
		}
		fresh := group == len(counts)
		if fresh {
			counts = append(counts, 0)
			order = append(order, group)
			for range q.items {
				output = append(output, 0)
			}
		}
		counts[group]++
		for k := range q.items {
			it, cell := &q.items[k], &output[group*width+k]
			value := int64(1)
			if it.kind != count {
				value = evaluate(it.code, db, rows, stack)
			}
			switch {
			case fresh:
				*cell = value
			case it.kind == minimum:
				*cell = min(*cell, value)
			case it.kind == maximum:
				*cell = max(*cell, value)
			case it.kind != plain:
				*cell += value
			}
		}
	}
	if q.order > 0 {
		order = sortRows(output, width, q.order-1, q.descending, order)
	}
	for _, row := range order[:min(len(order), q.limit)] {
		for k, it := range q.items {
			value := output[row*width+k]
			if k > 0 {
				out.WriteString(" | ")
			}
			if it.kind != count && len(it.code) == 1 && it.code[0].operation == 1 && db.columns[it.code[0].operand].isText {
				out.WriteString(db.words[value])
				continue
			}
			if it.kind == average {
				value /= counts[row]
			}
			fmt.Fprint(out, value)
		}
		out.WriteByte('\n')
	}
	fmt.Fprintf(out, "(%d rows)\n", len(order))
}

func main() {
	orders := int64(2000)
	if len(os.Args) > 1 {
		orders, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	db := newDatabase(orders)
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	for _, text := range []string{
		"SELECT c_region, COUNT(*), SUM(o_qty * o_price) FROM orders JOIN customers ON o_customer = c_id GROUP BY c_region ORDER BY 3 DESC",
		"SELECT p_category, AVG(o_price), MAX(o_qty), SUM(o_qty * (o_price - p_cost)) FROM orders JOIN products ON o_product = p_id WHERE o_day >= 90 AND o_day < 180 GROUP BY p_category ORDER BY 4 DESC LIMIT 5",
		"SELECT o_id, o_qty * o_price, c_region FROM orders JOIN customers ON o_customer = c_id WHERE c_segment = 'retail' AND o_qty * o_price > 40000 ORDER BY 2 DESC LIMIT 6",
		"SELECT o_customer, COUNT(*), SUM(o_qty) FROM orders WHERE NOT o_day = 13 GROUP BY o_customer ORDER BY 3 DESC LIMIT 5",
		"SELECT o_day / 30, MIN(o_price), MAX(o_price), COUNT(*) FROM orders JOIN products ON o_product = p_id JOIN customers ON o_customer = c_id WHERE p_category = 'category-3' OR c_region = 'north' AND c_credit > 5000 GROUP BY o_day / 30 ORDER BY 1",
		"SELECT o_id, o_price FROM orders WHERE o_qty + 1 > 15 ORDER BY 2 LIMIT 3",
		"SELECT o_nope FROM orders",
		"SELECT o_id FROM orders WHERE",
		"SELECT o_id FROM archive",
		"SELECT c_region FROM orders",
		"SELECT o_id FROM orders ORDER 2",
		"SELECT o_id FROM orders WHERE c_region = 'north",
	} {
		fmt.Fprintln(out, ">", text)
		q := &query{text: text, db: db, limit: 1000000000}
		if err := q.parse(); err != nil {
			fmt.Fprintln(out, "error:", err)
		} else {
			q.execute(out)
		}
	}
}
