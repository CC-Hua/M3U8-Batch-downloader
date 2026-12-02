#include "aes.h"

std::vector<uint8_t> IvFromSequence(uint64_t seq) {
    std::vector<uint8_t> iv(16, 0);
    for (int i = 15; i >= 8; --i) { iv[i] = (uint8_t)(seq & 0xFF); seq >>= 8; }
    return iv;
}

bool AesDecrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& iv, bool ecb, const std::vector<uint8_t>& input, std::vector<uint8_t>& output) {
    output.clear();
    if (key.size() != 16 || input.empty() || input.size() % 16 != 0) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE hkey = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return false;
    const wchar_t* mode = ecb ? BCRYPT_CHAIN_MODE_ECB : BCRYPT_CHAIN_MODE_CBC;
    if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)mode, (ULONG)((wcslen(mode) + 1) * sizeof(wchar_t)), 0) != 0) {
        BCryptCloseAlgorithmProvider(alg, 0); return false;
    }
    if (BCryptGenerateSymmetricKey(alg, &hkey, nullptr, 0, (PUCHAR)key.data(), (ULONG)key.size(), 0) != 0) {
        BCryptCloseAlgorithmProvider(alg, 0); return false;
    }
    std::vector<uint8_t> ivbuf = iv;
    if (ivbuf.size() != 16) ivbuf.assign(16, 0);
    output.resize(input.size());
    ULONG done = 0;
    NTSTATUS st = BCryptDecrypt(hkey, (PUCHAR)input.data(), (ULONG)input.size(), nullptr,
                                ecb ? nullptr : ivbuf.data(), ecb ? 0 : 16,
                                output.data(), (ULONG)output.size(), &done, 0);
    if (st == 0) {
        output.resize(done);
        // strip PKCS#7 padding if it is valid
        if (!output.empty() && output.size() % 16 == 0) {
            uint8_t pad = output.back();
            if (pad >= 1 && pad <= 16 && output.size() >= pad) {
                bool valid = true;
                for (size_t i = output.size() - pad; i < output.size(); ++i)
                    if (output[i] != pad) { valid = false; break; }
                if (valid) output.resize(output.size() - pad);
            }
        }
        ok = true;
    }
    BCryptDestroyKey(hkey);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}
