#include "VisitCrypto.hpp"
#include <algorithm>
#include <cstdio>
#include <openssl/sha.h>
#include <stdexcept>

using namespace MikuMikuDesktopPerch::Visit::Crypto;
namespace
{
void require(bool value, const char *what)
{
    if (!value)
        throw std::runtime_error(what);
}
template <size_t N> std::array<std::uint8_t, N> hex(const char *text)
{
    std::array<std::uint8_t, N> out{};
    for (size_t i = 0; i < N; ++i)
    {
        unsigned v = 0;
        std::sscanf(text + i * 2, "%2x", &v);
        out[i] = v;
    }
    return out;
}
void run()
{
    // The peer's private scalar is 1, so the ECDH secret is our public X coordinate.
    // Hashing its big-endian bytes is BCrypt's BCRYPT_KDF_HASH contract.
    const PublicKey generator =
        hex<64>("6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296"
                "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5");
    KeyPair mine, peer;
    require(mine.Make() && peer.Make(), "make real P256 keys");
    Bytes32 derived{}, expected{};
    SHA256(mine.Public().data(), 32, expected.data());
    require(mine.Agree(generator, derived) && derived == expected,
            "BCrypt-compatible SHA256 of big-endian ECDH secret");
    Bytes32 a{}, b{};
    require(mine.Agree(peer.Public(), a) && peer.Agree(mine.Public(), b) && a == b,
            "ECDH peers derive the same secret");
    PublicKey invalid{};
    require(!mine.Agree(invalid, a), "reject a point outside P256");
    const Bytes32 zero{};
    const auto proof = Hmac(zero, {{"joiner proves the code", 22}});
    require(proof == hex<32>("7a9a3420b623e20530f68dfd5d953028935ecc86e67932e5bb00dca79e05f754"),
            "upstream proof uses the exact 22-byte label");
    Cipher seal, open;
    require(seal.Set(zero) && open.Set(zero), "set AES256 GCM keys");
    std::vector<std::uint8_t> plain(16, 0), sealed, opened;
    const auto vector = hex<32>("cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919");
    require(seal.Seal(plain.data(), plain.size(), sealed) &&
                std::equal(sealed.begin(), sealed.end(), vector.begin(), vector.end()),
            "AES256 GCM zero-nonce known vector");
    auto damaged = sealed;
    damaged[2] ^= 1;
    require(!open.Open(damaged.data(), damaged.size(), opened) && opened.empty(),
            "tampered data exposes no plaintext");
    require(open.Open(sealed.data(), sealed.size(), opened) && opened == plain,
            "failed authentication does not consume the nonce");
    require(!open.Open(sealed.data(), sealed.size(), opened) && opened.empty(),
            "reject replay at next nonce");
    require(seal.Seal(plain.data(), plain.size(), sealed) &&
                open.Open(sealed.data(), sealed.size(), opened),
            "second sequential message uses next nonce");
    require(!seal.Seal(nullptr, 0, sealed), "empty plaintext is rejected");
    std::puts("Visit crypto: P256, CNG derivation, proof labels, AES-GCM vectors, tamper and "
              "replay passed");
}
} // namespace
int main()
{
    try
    {
        run();
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "Visit crypto: %s\n", e.what());
        return 1;
    }
}
