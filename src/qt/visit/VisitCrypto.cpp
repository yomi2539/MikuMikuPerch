#include "VisitCrypto.hpp"
#include <algorithm>
#include <climits>
#include <cstring>
#include <limits>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/params.h>
#include <openssl/rand.h>

namespace MikuMikuDesktopPerch::Visit::Crypto
{
namespace
{
template <class T, void (*Free)(T *)> using Handle = std::unique_ptr<T, decltype(Free)>;
using Pkey = Handle<EVP_PKEY, EVP_PKEY_free>;
using PkeyContext = Handle<EVP_PKEY_CTX, EVP_PKEY_CTX_free>;
using CipherContext = Handle<EVP_CIPHER_CTX, EVP_CIPHER_CTX_free>;
void NonceOf(std::uint64_t number, std::uint8_t nonce[12])
{
    std::memset(nonce, 0, 12);
    for (int i = 0; i < 8; ++i)
        nonce[11 - i] = static_cast<std::uint8_t>(number >> (i * 8));
}
} // namespace
bool Random(void *to, size_t size)
{
    if (!to && size)
        return false;
    auto *bytes = static_cast<std::uint8_t *>(to);
    while (size)
    {
        const auto part = static_cast<int>(std::min<size_t>(size, INT_MAX));
        if (RAND_bytes(bytes, part) != 1)
            return false;
        bytes += part;
        size -= part;
    }
    return true;
}
KeyPair::KeyPair() = default;
KeyPair::~KeyPair()
{
    EVP_PKEY_free(static_cast<EVP_PKEY *>(key));
}
bool KeyPair::Make()
{
    EVP_PKEY_free(static_cast<EVP_PKEY *>(key));
    key = nullptr;
    pub = {};
    Pkey generated(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "prime256v1"), EVP_PKEY_free);
    std::uint8_t encoded[65]{};
    size_t size = 0;
    if (!generated ||
        EVP_PKEY_get_octet_string_param(generated.get(), OSSL_PKEY_PARAM_PUB_KEY, encoded,
                                        sizeof(encoded), &size) != 1 ||
        size != 65 || encoded[0] != 4)
        return false;
    std::copy(encoded + 1, encoded + 65, pub.begin());
    key = generated.release();
    return true;
}
bool KeyPair::Agree(const PublicKey &theirs, Bytes32 &shared) const
{
    shared = {};
    if (!key)
        return false;
    std::uint8_t encoded[65]{4};
    std::copy(theirs.begin(), theirs.end(), encoded + 1);
    char group[] = "prime256v1";
    OSSL_PARAM parameters[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, group, 0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, encoded, sizeof(encoded)),
        OSSL_PARAM_construct_end()};
    PkeyContext importer(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY *raw = nullptr;
    if (!importer || EVP_PKEY_fromdata_init(importer.get()) != 1 ||
        EVP_PKEY_fromdata(importer.get(), &raw, EVP_PKEY_PUBLIC_KEY, parameters) != 1)
        return false;
    Pkey peer(raw, EVP_PKEY_free);
    PkeyContext derive(EVP_PKEY_CTX_new(static_cast<EVP_PKEY *>(key), nullptr), EVP_PKEY_CTX_free);
    Bytes32 secret{};
    size_t size = secret.size();
    unsigned int hashSize = 0;
    const bool ok = derive && EVP_PKEY_derive_init(derive.get()) == 1 &&
                    EVP_PKEY_derive_set_peer(derive.get(), peer.get()) == 1 &&
                    EVP_PKEY_derive(derive.get(), secret.data(), &size) == 1 && size == 32 &&
                    EVP_Digest(secret.data(), secret.size(), shared.data(), &hashSize, EVP_sha256(),
                               nullptr) == 1 &&
                    hashSize == 32;
    OPENSSL_cleanse(secret.data(), secret.size());
    if (!ok)
        shared = {};
    return ok;
}
Bytes32 Hmac(const Bytes32 &key, std::initializer_list<Part> parts)
{
    Bytes32 out{};
    Handle<EVP_MAC, EVP_MAC_free> mac(EVP_MAC_fetch(nullptr, "HMAC", nullptr), EVP_MAC_free);
    Handle<EVP_MAC_CTX, EVP_MAC_CTX_free> context(mac ? EVP_MAC_CTX_new(mac.get()) : nullptr,
                                                  EVP_MAC_CTX_free);
    char digest[] = "SHA256";
    OSSL_PARAM params[] = {OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_DIGEST, digest, 0),
                           OSSL_PARAM_construct_end()};
    bool ok = context && EVP_MAC_init(context.get(), key.data(), key.size(), params) == 1;
    for (const auto &part : parts)
        if (ok && part.size)
            ok = part.data &&
                 EVP_MAC_update(context.get(), static_cast<const unsigned char *>(part.data),
                                part.size) == 1;
    size_t size = 0;
    if (!ok || EVP_MAC_final(context.get(), out.data(), &size, out.size()) != 1 ||
        size != out.size())
        Random(out.data(), out.size());
    return out;
}
bool Same(const std::uint8_t *a, const std::uint8_t *b, size_t size)
{
    return !size || (a && b && CRYPTO_memcmp(a, b, size) == 0);
}
Cipher::Cipher() = default;
Cipher::~Cipher()
{
    if (key)
    {
        OPENSSL_cleanse(key, sizeof(Bytes32));
        delete static_cast<Bytes32 *>(key);
    }
}
bool Cipher::Set(const Bytes32 &value)
{
    if (key)
    {
        OPENSSL_cleanse(key, sizeof(Bytes32));
        delete static_cast<Bytes32 *>(key);
    }
    key = new Bytes32(value);
    count = 0;
    return true;
}
bool Cipher::Seal(const std::uint8_t *text, size_t size, std::vector<std::uint8_t> &out)
{
    out.clear();
    if (!key || !text || !size || size > INT_MAX ||
        count == std::numeric_limits<std::uint64_t>::max())
        return false;
    std::uint8_t nonce[12];
    NonceOf(count, nonce);
    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::vector<std::uint8_t> sealed(size + Tag);
    int got = 0, last = 0;
    if (!context ||
        EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr,
                           static_cast<Bytes32 *>(key)->data(), nonce) != 1 ||
        EVP_EncryptUpdate(context.get(), sealed.data(), &got, text, static_cast<int>(size)) != 1 ||
        EVP_EncryptFinal_ex(context.get(), sealed.data() + got, &last) != 1 ||
        static_cast<size_t>(got + last) != size ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG, Tag, sealed.data() + size) != 1)
        return false;
    out.swap(sealed);
    ++count;
    return true;
}
bool Cipher::Open(const std::uint8_t *sealed, size_t size, std::vector<std::uint8_t> &out)
{
    out.clear();
    if (!key || !sealed || size <= Tag || size - Tag > INT_MAX ||
        count == std::numeric_limits<std::uint64_t>::max())
        return false;
    const size_t length = size - Tag;
    std::uint8_t nonce[12];
    NonceOf(count, nonce);
    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::vector<std::uint8_t> text(length);
    int got = 0, last = 0;
    const bool ok = context &&
                    EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr,
                                       static_cast<Bytes32 *>(key)->data(), nonce) == 1 &&
                    EVP_DecryptUpdate(context.get(), text.data(), &got, sealed,
                                      static_cast<int>(length)) == 1 &&
                    EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG, Tag,
                                        const_cast<std::uint8_t *>(sealed + length)) == 1 &&
                    EVP_DecryptFinal_ex(context.get(), text.data() + got, &last) == 1 &&
                    static_cast<size_t>(got + last) == length;
    if (!ok)
    {
        OPENSSL_cleanse(text.data(), text.size());
        return false;
    }
    out.swap(text);
    ++count;
    return true;
}
} // namespace MikuMikuDesktopPerch::Visit::Crypto
