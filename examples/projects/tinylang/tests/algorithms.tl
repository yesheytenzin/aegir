# Sorting, primes, closures and higher-order functions.
fn filter(xs, keep) {
    let out = [];
    for x in xs {
        if keep(x) {
            push(out, x);
        }
    }
    return out;
}

fn map(xs, f) {
    let out = [];
    for x in xs {
        push(out, f(x));
    }
    return out;
}

fn quicksort(xs) {
    if len(xs) < 2 {
        return xs;
    }
    let pivot = xs[len(xs) / 2];
    return quicksort(filter(xs, fn(x) { return x < pivot; }))
        + filter(xs, fn(x) { return x == pivot; })
        + quicksort(filter(xs, fn(x) { return x > pivot; }));
}

let numbers = [];
let seed = 7;
for i in range(20) {
    seed = (seed * 137 + 41) % 1009;
    push(numbers, seed);
}
print numbers;
print quicksort(numbers);
print quicksort(["pear", "apple", "fig", "date"]);

fn primes(limit) {
    let composite = map(range(limit), fn(i) { return false; });
    let out = [];
    for i in range(limit) {
        if i >= 2 and not composite[i] {
            push(out, i);
            let k = i * i;
            while k < limit {
                composite[k] = true;
                k = k + i;
            }
        }
    }
    return out;
}
print primes(60);

fn counter(step) {
    let n = 0;
    return fn() {
        n = n + step;
        return n;
    };
}
let one = counter(1);
let ten = counter(10);
one();
one();
ten();
print one(), ten();

fn fib(n) {
    if n < 2 {
        return n;
    }
    return fib(n - 1) + fib(n - 2);
}
print map(range(15), fib);

fn hanoi(n, from, to, other) {
    if n == 0 {
        return 0;
    }
    return hanoi(n - 1, from, other, to) + 1 + hanoi(n - 1, other, to, from);
}
print "hanoi", hanoi(6, "a", "b", "c");
