#ifndef HMAC_SHA256_H
#define HMAC_SHA256_H

#include <cstdint>
#include <string>
#include <vector>

// Self-contained HMAC-SHA256 (no OpenSSL). Used for session tickets.
namespace hmac_sha256 {

std::vector<std::uint8_t> hash(const std::uint8_t* data, std::size_t len);
std::vector<std::uint8_t> hmac(const std::uint8_t* key, std::size_t keyLen,
                               const std::uint8_t* data, std::size_t dataLen);
std::string hmacHex(const std::string& key, const std::string& data);

}  // namespace hmac_sha256

#endif
