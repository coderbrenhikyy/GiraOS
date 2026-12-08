#include <iostream>
using namespace std;
struct Conta { long saldo; int id; };
static void deposita(Conta* c, long v) { c->saldo += v; }
int main() {
    Conta c = {100, 7};
    deposita(&c, 250);
    bool ok = c.saldo > 300;
    std::cout << "conta " << c.id << " saldo=" << c.saldo << " ok=" << ok << std::endl;
    for (auto i = 0; i < 3; i++) cout << i << (i < 2 ? "," : "\n");
    char letra = 'G';
    cout << letra << "iraOS" << endl;
    return 0;
}

