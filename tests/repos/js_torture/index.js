function fatorial(n) {
  let r = 1;
  for (let i = 2; i <= n; i++) r = r * i;
  return r;
}

const v = [5, 3, 9, 1, 7];
let maior = v[0];
let soma = 0;
for (let i = 0; i < v.length; i++) {
  soma += v[i];
  if (v[i] > maior) maior = v[i];
}
console.log("soma = " + soma + " maior = " + maior);
console.log("fatorial(10) = " + fatorial(10));

const obj = { nome: "GiraOS", versao: 12 };
console.log(obj.nome + " v" + obj.versao);

let s = "";
let k = 0;
while (k < 5) {
  if (k % 2 === 0) s += "p"; else s += "i";
  k++;
}
console.log(s);
console.log(7 % 3, 2 * 3 + 1, 10 / 4);

