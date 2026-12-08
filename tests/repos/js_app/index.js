function fib(n) {
  if (n < 2) return n;
  return fib(n - 1) + fib(n - 2);
}

const nomes = ["girassol", "omni", "forge"];
let total = 0;
for (let i = 0; i < nomes.length; i++) {
  total += nomes[i].length;
  console.log(i + ": " + nomes[i]);
}
console.log("total = " + total);
console.log("fib14 = " + fib(14));

