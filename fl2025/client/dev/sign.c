// Signs the auto-update manifest (launcher/update.h). The private key stays on the publisher's PC.
//   sign.exe key <update-signing.key> <update_key.h>    makes the key once, and writes the public header
//   sign.exe sign <update-signing.key> <file> <out.sig>
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#pragma comment(lib, "bcrypt.lib")

static size_t load(const wchar_t *path, BYTE *b, size_t cap) {
    FILE *f;
    size_t n;
    if (_wfopen_s(&f, path, L"rb")) return 0;
    n = fread(b, 1, cap, f);
    fclose(f);
    return n < cap ? n : 0;
}

static int save(const wchar_t *path, const void *d, size_t n) {
    FILE *f;
    if (_wfopen_s(&f, path, L"wb")) return 0;
    n -= fwrite(d, 1, n, f);
    return !fclose(f) && !n;
}

int wmain(int argc, wchar_t **argv) {
    static BYTE data[1 << 20];
    BYTE priv[256], pub[72], sig[64], hash[32];
    BCRYPT_KEY_HANDLE k = NULL;
    ULONG n = 0;
    size_t len;
    if (argc == 4 && !wcscmp(argv[1], L"key")) {
        char h[1024];
        int i, o;
        if ((len = load(argv[2], priv, sizeof(priv))) != 0) {
            if (BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, NULL, BCRYPT_ECCPRIVATE_BLOB, &k, priv, (ULONG)len, 0)) goto bad;
        } else {
            // never replace a key that installed copies trust, and never overwrite a file we couldn't read
            if (GetFileAttributesW(argv[2]) != INVALID_FILE_ATTRIBUTES || GetFileAttributesW(argv[3]) != INVALID_FILE_ATTRIBUTES) {
                fprintf(stderr, "update-signing.key is missing. Restore it. (Deleting update_key.h makes a new key, "
                                "and installed copies then refuse your updates.)\n");
                return 1;
            }
            if (BCryptGenerateKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, &k, 256, 0) || BCryptFinalizeKeyPair(k, 0)) goto bad;
            if (BCryptExportKey(k, NULL, BCRYPT_ECCPRIVATE_BLOB, priv, sizeof(priv), &n, 0) || !save(argv[2], priv, n)) goto bad;
        }
        if (BCryptExportKey(k, NULL, BCRYPT_ECCPUBLIC_BLOB, pub, sizeof(pub), &n, 0) || n != sizeof(pub)) goto bad;
        o = sprintf_s(h, sizeof(h), "// The public half of the key that signs updates (dev/sign.c).\n"
                                    "static const unsigned char UPDATE_PUBKEY[72] = {");
        for (i = 0; i < 72; i++) o += sprintf_s(h + o, sizeof(h) - o, "%s0x%02x,", i % 12 ? " " : "\n    ", pub[i]);
        o += sprintf_s(h + o, sizeof(h) - o, "\n};\n");
        return save(argv[3], h, o) ? 0 : 1;
    }
    if (argc == 5 && !wcscmp(argv[1], L"sign")) {
        if ((len = load(argv[2], priv, sizeof(priv))) == 0
            || BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, NULL, BCRYPT_ECCPRIVATE_BLOB, &k, priv, (ULONG)len, 0)) goto bad;
        if ((len = load(argv[3], data, sizeof(data))) == 0
            || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, data, (ULONG)len, hash, 32)
            || BCryptSignHash(k, NULL, hash, 32, sig, sizeof(sig), &n, 0) || n != 64) goto bad;
        return save(argv[4], sig, 64) ? 0 : 1;
    }
    fprintf(stderr, "usage: sign key <keyfile> <header> | sign sign <keyfile> <file> <sigfile>\n");
    return 2;
bad:
    fprintf(stderr, "sign: failed\n");
    return 1;
}
