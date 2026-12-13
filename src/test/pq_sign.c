// Test-only binary. Reads 32-byte digests, writes a fixed public key then
// one deterministic signature per digest. No user keys or wallet access.
#include "../crypto/mldsa_sign.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char** argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const char* context = "Reliquiae/PQTest/Spend/v1";
    uint8_t seed[32] = {1};
    const uint8_t rnd[32] = {0};
    if (argc != 1) {
        // Four block signers plus one deliberately unregistered test key.
        if (argc != 2 || strlen(argv[1]) != 1 || argv[1][0] < '0' || argv[1][0] > '4') return 1;
        seed[0] = 100 + (argv[1][0] - '0');
        context = "Reliquiae/PQTest/Block/v1";
    }
    uint8_t pk[1952], sk[4032], digest[32], sig[3309];
    if (test_ml_keypair(pk, sk, seed) || fwrite(pk, 1, sizeof(pk), stdout) != sizeof(pk)) return 1;
    for (;;) {
        size_t n = fread(digest, 1, sizeof(digest), stdin);
        if (!n && feof(stdin)) return fflush(stdout) == 0 ? 0 : 1;
        if (n != sizeof(digest) ||
            test_ml_sign(sig, digest, n, (const uint8_t*)context, strlen(context), rnd, sk) ||
            fwrite(sig, 1, sizeof(sig), stdout) != sizeof(sig)) return 1;
    }
}
