# Values, operators and control flow.
let a = 7;
let b = 3;
print a + b, a - b, a * b, a / b, a % b, -a;
print a < b, a <= b, a > b, a >= b, a == b, a != b;
print 1 + 2 * 3 - 4 / 2, (1 + 2) * 3, 10 - 4 - 3;
print true and false, true or false, not nil, nil or "default", 0 and "zero is true";
print "tab\there", "quote \"q\"", "back\\slash";

{
    let a = "inner";
    print a;
}
print a;

fn grade(points) {
    if points >= 90 {
        return "A";
    } else if points >= 75 {
        return "B";
    } else {
        return "C";
    }
}
for points in [95, 80, 12] {
    print points, grade(points);
}

# Collatz lengths.
let n = 27;
let steps = 0;
while n != 1 {
    if n % 2 == 0 {
        n = n / 2;
    } else {
        n = 3 * n + 1;
    }
    steps = steps + 1;
}
print "collatz", steps;

let i = 0;
while true {
    i = i + 1;
    if i == 3 {
        continue;
    }
    if i > 6 {
        break;
    }
    print i;
}
fn nothing() {
}
print nothing(), grade;
