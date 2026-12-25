# Lists are shared, grow in place and may contain themselves.
let xs = [1, "two", [3, nil], true];
print xs, len(xs), xs[-1], xs[1][0];
let ys = xs;
push(ys, "added");
print xs == ys, len(xs);
xs[0] = [];
print ys;
print pop(ys), pop(ys), ys;
print [1, 2] + [3] == [1, 2, 3], [1] == ["1"];
print join(["a", 2, nil], "-"), str(12) + "!", len("hello"), "hello"[1];
let loop = [];
push(loop, loop);
print loop;
let grid = [];
for r in range(3) {
    let row = [];
    for c in range(4) {
        push(row, r * c);
    }
    push(grid, row);
}
for row in grid {
    print join(row, " ");
}
