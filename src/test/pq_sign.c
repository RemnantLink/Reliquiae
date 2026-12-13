// Test-only binary. Reads 32-byte digests, writes a fixed public key then
// one deterministic signature per digest. No user keys or wallet access.
#include "mldsa_sign.h"
#include <stdio.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main(void)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const uint8_t context[] = "Reliquiae/PQTest/Spend/v1";
    const uint8_t seed[32] = {1}, rnd[32] = {0};
    uint8_t pk[1952], sk[4032], digest[32], sig[3309];
    if (test_ml_keypair(pk, sk, seed) || fwrite(pk, 1, sizeof(pk), stdout) != sizeof(pk)) return 1;
    for (;;) {
        size_t n = fread(digest, 1, sizeof(digest), stdin);
        if (!n && feof(stdin)) return fflush(stdout) == 0 ? 0 : 1;
        if (n != sizeof(digest) ||
            test_ml_sign(sig, digest, n, context, sizeof(context) - 1, rnd, sk) ||
            fwrite(sig, 1, sizeof(sig), stdout) != sizeof(sig)) return 1;
    }
}
