#include "PicoPlayerTls.h"

#include <LittleFS.h>
#include <WiFi.h>
#include <bearssl/bearssl.h>
#include <vector>

// This file contains the small certificate generator used by the optional
// browser microphone feature. It writes just the DER structures this firmware
// needs: a local EC root CA, an EC HTTPS leaf certificate, and an iOS profile.

namespace {

using Bytes = std::vector<uint8_t>;

// Certificate and key material is generated once and stored in LittleFS.
const char *ROOT_CERT_PATH = "/pico-player-local-root-ca.pem";
const char *ROOT_KEY_PATH = "/pico-player-local-root-key.pem";
const char *SERVER_CERT_PATH = "/pico-player-local-server.pem";
const char *SERVER_KEY_PATH = "/pico-player-local-server-key.pem";
const char *TLS_META_PATH = "/pico-player-local-tls.txt";

// OIDs used in the generated X.509 structures.
const char ROOT_CN[] = "Pico Player Local Root CA";
const uint8_t OID_CN[] = {0x55, 0x04, 0x03};
const uint8_t OID_EC_PUBLIC_KEY[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01};
const uint8_t OID_PRIME256V1[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07};
const uint8_t OID_ECDSA_WITH_SHA256[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02};
const uint8_t OID_BASIC_CONSTRAINTS[] = {0x55, 0x1D, 0x13};
const uint8_t OID_KEY_USAGE[] = {0x55, 0x1D, 0x0F};
const uint8_t OID_EXT_KEY_USAGE[] = {0x55, 0x1D, 0x25};
const uint8_t OID_SUBJECT_ALT_NAME[] = {0x55, 0x1D, 0x11};
const uint8_t OID_SERVER_AUTH[] = {0x2B, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01};

// BearSSL keys point into caller-owned buffers, so the buffers live with the structs.
struct EcKeyPair {
  br_ec_private_key sk;
  br_ec_public_key pk;
  uint8_t priv[BR_EC_KBUF_PRIV_MAX_SIZE];
  uint8_t pub[BR_EC_KBUF_PUB_MAX_SIZE];
};

// Minimal civil-date representation for certificate validity windows.
struct DateParts {
  int year;
  int month;
  int day;
};

// Byte-vector helpers keep DER assembly readable without a full ASN.1 library.
void append(Bytes &out, const Bytes &part) {
  out.insert(out.end(), part.begin(), part.end());
}

void appendRaw(Bytes &out, const uint8_t *data, size_t len) {
  out.insert(out.end(), data, data + len);
}

Bytes rawBytes(const uint8_t *data, size_t len) {
  return Bytes(data, data + len);
}

Bytes stringBytes(const String &value) {
  Bytes out;
  out.reserve(value.length());
  for (size_t i = 0; i < value.length(); i++) {
    out.push_back((uint8_t)value[i]);
  }
  return out;
}

Bytes concat(const std::initializer_list<Bytes> &parts) {
  Bytes out;
  size_t len = 0;
  for (const Bytes &part : parts) {
    len += part.size();
  }
  out.reserve(len);
  for (const Bytes &part : parts) {
    append(out, part);
  }
  return out;
}

// DER length encoding: short form below 128 bytes, long form otherwise.
void appendLength(Bytes &out, size_t len) {
  if (len < 128) {
    out.push_back((uint8_t)len);
    return;
  }

  uint8_t tmp[4];
  uint8_t count = 0;
  while (len > 0 && count < sizeof(tmp)) {
    tmp[count++] = (uint8_t)(len & 0xff);
    len >>= 8;
  }
  out.push_back(0x80 | count);
  while (count > 0) {
    out.push_back(tmp[--count]);
  }
}

// Wraps a content payload in a DER tag and length.
Bytes der(uint8_t tag, const Bytes &content) {
  Bytes out;
  out.reserve(1 + 4 + content.size());
  out.push_back(tag);
  appendLength(out, content.size());
  append(out, content);
  return out;
}

Bytes derSequence(const Bytes &content) {
  return der(0x30, content);
}

Bytes derSequence(const std::initializer_list<Bytes> &parts) {
  return derSequence(concat(parts));
}

Bytes derSet(const Bytes &content) {
  return der(0x31, content);
}

Bytes derOid(const uint8_t *oid, size_t len) {
  return der(0x06, rawBytes(oid, len));
}

Bytes derUtf8(const String &value) {
  return der(0x0C, stringBytes(value));
}

Bytes derIa5Tagged(uint8_t tag, const String &value) {
  return der(tag, stringBytes(value));
}

Bytes derTime(const String &value) {
  uint8_t tag = value.length() == 13 ? 0x17 : 0x18;
  return der(tag, rawBytes((const uint8_t *)value.c_str(), value.length()));
}

Bytes derBoolean(bool value) {
  Bytes content;
  content.push_back(value ? 0xff : 0x00);
  return der(0x01, content);
}

Bytes derInteger(uint32_t value) {
  Bytes content;
  bool started = false;
  for (int i = 3; i >= 0; i--) {
    uint8_t b = (uint8_t)(value >> (i * 8));
    if (b != 0 || started) {
      content.push_back(b);
      started = true;
    }
  }
  if (content.empty()) {
    content.push_back(0);
  }
  if (content[0] & 0x80) {
    content.insert(content.begin(), 0);
  }
  return der(0x02, content);
}

Bytes derIntegerBytes(const uint8_t *data, size_t len) {
  size_t start = 0;
  while (start + 1 < len && data[start] == 0) {
    start++;
  }
  Bytes content(data + start, data + len);
  if (content.empty()) {
    content.push_back(0);
  }
  if (content[0] & 0x80) {
    content.insert(content.begin(), 0);
  }
  return der(0x02, content);
}

Bytes derOctetString(const Bytes &value) {
  return der(0x04, value);
}

Bytes derBitString(const uint8_t *data, size_t len, uint8_t unusedBits = 0) {
  Bytes content;
  content.reserve(len + 1);
  content.push_back(unusedBits);
  appendRaw(content, data, len);
  return der(0x03, content);
}

Bytes derTagged(uint8_t tag, const Bytes &value) {
  return der(tag, value);
}

Bytes algorithmEcdsaSha256() {
  return derSequence({derOid(OID_ECDSA_WITH_SHA256, sizeof(OID_ECDSA_WITH_SHA256))});
}

// X.509 uses distinguished names with one CN attribute in this firmware.
Bytes distinguishedName(const String &cn) {
  return derSequence({
    derSet(derSequence({
      derOid(OID_CN, sizeof(OID_CN)),
      derUtf8(cn)
    }))
  });
}

// Encodes the P-256 public key in SubjectPublicKeyInfo form.
Bytes subjectPublicKeyInfo(const br_ec_public_key &pk) {
  return derSequence({
    derSequence({
      derOid(OID_EC_PUBLIC_KEY, sizeof(OID_EC_PUBLIC_KEY)),
      derOid(OID_PRIME256V1, sizeof(OID_PRIME256V1))
    }),
    derBitString(pk.q, pk.qlen)
  });
}

// Builds one X.509 extension with the requested critical flag.
Bytes extension(const uint8_t *oid, size_t oidLen, bool critical, const Bytes &value) {
  Bytes content;
  append(content, derOid(oid, oidLen));
  if (critical) {
    append(content, derBoolean(true));
  }
  append(content, derOctetString(value));
  return derSequence(content);
}

// Marks the generated root as a CA and generated server certs as non-CA leaves.
Bytes basicConstraints(bool ca) {
  if (ca) {
    return derSequence({
      derBoolean(true),
      derInteger(0)
    });
  }
  return derSequence(Bytes());
}

// Encodes CA keyCertSign/cRLSign or leaf digitalSignature usage.
Bytes keyUsage(bool ca) {
  uint8_t byte = ca ? 0x06 : 0x80;
  return derBitString(&byte, 1, ca ? 1 : 7);
}

// Adds the serverAuth EKU that Apple requires for TLS server certificates.
Bytes extendedKeyUsageServer() {
  return derSequence({
    derOid(OID_SERVER_AUTH, sizeof(OID_SERVER_AUTH))
  });
}

// IP SANs are raw 4-byte IPv4 addresses in GeneralName form.
void appendIpName(Bytes &names, const IPAddress &ip) {
  if (!ip.isSet()) {
    return;
  }
  uint8_t addr[4] = {ip[0], ip[1], ip[2], ip[3]};
  append(names, der(0x87, rawBytes(addr, sizeof(addr))));
}

// Converts the compiler build month name into a numeric month.
int monthFromBuildName(const char *month) {
  const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
  for (int i = 0; i < 12; i++) {
    if (strncmp(month, months + i * 3, 3) == 0) {
      return i + 1;
    }
  }
  return 6;
}

// The Pico usually has no reliable RTC, so certificate dates use build time.
DateParts firmwareBuildDate() {
  char monthName[4] = {0};
  int day = 20;
  int year = 2026;
  if (sscanf(__DATE__, "%3s %d %d", monthName, &day, &year) != 3) {
    return {2026, 6, 20};
  }
  return {year, monthFromBuildName(monthName), day};
}

// Date conversion helpers avoid pulling in larger time libraries.
int32_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int)doe - 719468;
}

DateParts civilFromDays(int32_t z) {
  z += 719468;
  const int era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int y = (int)yoe + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned d = doy - (153 * mp + 2) / 5 + 1;
  const unsigned m = mp + (mp < 10 ? 3 : -9);
  y += m <= 2;
  return {y, (int)m, (int)d};
}

String twoDigits(int value) {
  String out;
  if (value < 10) {
    out += '0';
  }
  out += String(value);
  return out;
}

// Returns UTCTime before 2050 and GeneralizedTime from 2050 onward.
String certTimeFromBuildOffset(int days) {
  DateParts build = firmwareBuildDate();
  DateParts date = civilFromDays(daysFromCivil(build.year, build.month, build.day) + days);
  String out;
  if (date.year >= 2050) {
    out += String(date.year);
  } else {
    out += twoDigits(date.year % 100);
  }
  out += twoDigits(date.month);
  out += twoDigits(date.day);
  out += F("000000Z");
  return out;
}

// SANs include mDNS hostnames, the router-assigned IP, and setup-mode IP.
Bytes subjectAltNames(const String &hostname, const IPAddress &ip) {
  String clean = hostname.length() > 0 ? hostname : String(F("pico-player"));
  Bytes names;
  append(names, derIa5Tagged(0x82, clean + F(".local")));
  if (clean != F("pico-player")) {
    append(names, derIa5Tagged(0x82, F("pico-player.local")));
  }
  appendIpName(names, ip);
  appendIpName(names, IPAddress(192, 168, 4, 1));
  return derSequence(names);
}

// Root and leaf certificates share the same compact extension builder.
Bytes certificateExtensions(bool ca, const String &hostname, const IPAddress &ip) {
  Bytes content;
  append(content, extension(OID_BASIC_CONSTRAINTS, sizeof(OID_BASIC_CONSTRAINTS), true, basicConstraints(ca)));
  append(content, extension(OID_KEY_USAGE, sizeof(OID_KEY_USAGE), true, keyUsage(ca)));
  if (!ca) {
    append(content, extension(OID_EXT_KEY_USAGE, sizeof(OID_EXT_KEY_USAGE), false, extendedKeyUsageServer()));
    append(content, extension(OID_SUBJECT_ALT_NAME, sizeof(OID_SUBJECT_ALT_NAME), false, subjectAltNames(hostname, ip)));
  }
  return derSequence(content);
}

// Seeds BearSSL's DRBG from the RP2040/RP2350 random source exposed by the core.
void randomBytes(uint8_t *out, size_t len) {
  uint32_t word = 0;
  for (size_t i = 0; i < len; i++) {
    if ((i & 3) == 0) {
      word = rp2040.hwrand32();
    }
    out[i] = (uint8_t)(word >> ((i & 3) * 8));
  }
}

// Initializes the HMAC-DRBG used for keys and serial numbers.
void initDrbg(br_hmac_drbg_context &rng) {
  uint8_t seed[64];
  randomBytes(seed, sizeof(seed));
  br_hmac_drbg_init(&rng, &br_sha256_vtable, seed, sizeof(seed));
}

// Generates a P-256 private/public key pair.
bool generateKey(EcKeyPair &key, br_hmac_drbg_context &rng) {
  size_t privLen = br_ec_keygen(&rng.vtable, &br_ec_prime_i15, &key.sk, key.priv, BR_EC_secp256r1);
  if (privLen == 0) {
    return false;
  }
  size_t pubLen = br_ec_compute_pub(&br_ec_prime_i15, &key.pk, key.pub, &key.sk);
  return pubLen != 0;
}

// Assembles and signs one X.509 certificate.
Bytes makeCertificate(const String &subjectCn,
                      const String &issuerCn,
                      const br_ec_public_key &subjectPk,
                      const br_ec_private_key &issuerSk,
                      bool ca,
                      const String &hostname,
                      const IPAddress &ip,
                      const String &notBefore,
                      const String &notAfter,
                      br_hmac_drbg_context &rng) {
  uint8_t serial[16];
  br_hmac_drbg_generate(&rng, serial, sizeof(serial));
  serial[0] &= 0x7f;
  if (serial[0] == 0) {
    serial[0] = 1;
  }

  Bytes tbs = derSequence({
    derTagged(0xA0, derInteger(2)),
    derIntegerBytes(serial, sizeof(serial)),
    algorithmEcdsaSha256(),
    distinguishedName(issuerCn),
    derSequence({
      derTime(notBefore),
      derTime(notAfter)
    }),
    distinguishedName(subjectCn),
    subjectPublicKeyInfo(subjectPk),
    derTagged(0xA3, certificateExtensions(ca, hostname, ip))
  });

  uint8_t digest[32];
  br_sha256_context sha;
  br_sha256_init(&sha);
  br_sha256_update(&sha, tbs.data(), tbs.size());
  br_sha256_out(&sha, digest);

  uint8_t signature[80];
  size_t signatureLen = br_ecdsa_i15_sign_asn1(&br_ec_prime_i15, &br_sha256_vtable, digest, &issuerSk, signature);
  if (signatureLen == 0) {
    return Bytes();
  }

  return derSequence({
    tbs,
    algorithmEcdsaSha256(),
    derBitString(signature, signatureLen)
  });
}

// Local base64 encoding is used for PEM and mobileconfig payloads.
String base64EncodeLocal(const uint8_t *data, size_t length) {
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  String out;
  out.reserve(((length + 2) / 3) * 4);
  for (size_t i = 0; i < length; i += 3) {
    uint32_t value = ((uint32_t)data[i]) << 16;
    if (i + 1 < length) {
      value |= ((uint32_t)data[i + 1]) << 8;
    }
    if (i + 2 < length) {
      value |= data[i + 2];
    }
    out += alphabet[(value >> 18) & 0x3f];
    out += alphabet[(value >> 12) & 0x3f];
    out += (i + 1 < length) ? alphabet[(value >> 6) & 0x3f] : '=';
    out += (i + 2 < length) ? alphabet[value & 0x3f] : '=';
  }
  return out;
}

// Converts DER bytes into PEM with 64-character lines.
String pemWrap(const char *label, const Bytes &derBytes) {
  String b64 = base64EncodeLocal(derBytes.data(), derBytes.size());
  String out;
  out.reserve(b64.length() + 80);
  out += F("-----BEGIN ");
  out += label;
  out += F("-----\n");
  for (size_t i = 0; i < b64.length(); i += 64) {
    out += b64.substring(i, i + 64);
    out += '\n';
  }
  out += F("-----END ");
  out += label;
  out += F("-----\n");
  return out;
}

// BearSSL already knows how to encode EC private keys correctly.
bool encodePrivateKeyPem(const br_ec_private_key &sk, const br_ec_public_key &pk, String &pem) {
  size_t len = br_encode_ec_pkcs8_der(nullptr, &sk, &pk);
  if (len == 0) {
    return false;
  }
  Bytes derKey(len);
  if (br_encode_ec_pkcs8_der(derKey.data(), &sk, &pk) != len) {
    return false;
  }
  pem = pemWrap("PRIVATE KEY", derKey);
  return true;
}

// Reads a whole small PEM/profile text file from LittleFS.
bool readText(const char *path, String &out) {
  out = "";
  if (!LittleFS.exists(path)) {
    return false;
  }
  File file = LittleFS.open(path, "r");
  if (!file) {
    return false;
  }
  out.reserve(file.size() + 1);
  while (file.available()) {
    out += (char)file.read();
  }
  file.close();
  return true;
}

// Writes a whole small PEM/profile text file to LittleFS.
bool writeText(const char *path, const String &value) {
  File file = LittleFS.open(path, "w");
  if (!file) {
    return false;
  }
  size_t written = file.print(value);
  file.close();
  return written == value.length();
}

// Tracks the hostname and IP that the current server certificate covers.
String expectedMeta(const String &hostname, const IPAddress &ip) {
  String meta;
  meta.reserve(hostname.length() + 32);
  meta += hostname.length() > 0 ? hostname : String(F("pico-player"));
  meta += '\n';
  meta += ip.isSet() ? ip.toString() : String();
  meta += '\n';
  return meta;
}

// The leaf certificate must be regenerated when DHCP assigns a new address.
bool serverMaterialMatches(const String &hostname, const IPAddress &ip) {
  if (!LittleFS.exists(SERVER_CERT_PATH) || !LittleFS.exists(SERVER_KEY_PATH) || !LittleFS.exists(TLS_META_PATH)) {
    return false;
  }
  String meta;
  return readText(TLS_META_PATH, meta) && meta == expectedMeta(hostname, ip);
}

// Generates a new HTTPS leaf certificate signed by the stored local root.
bool writeServerMaterial(const String &hostname,
                         const IPAddress &ip,
                         const br_ec_private_key &rootSk,
                         br_hmac_drbg_context &rng,
                         String &error) {
  EcKeyPair serverKey;
  if (!generateKey(serverKey, rng)) {
    error = F("Could not generate the HTTPS server key.");
    return false;
  }

  String clean = hostname.length() > 0 ? hostname : String(F("pico-player"));
  Bytes cert = makeCertificate(clean + F(".local"), ROOT_CN, serverKey.pk, rootSk, false, clean, ip,
                               certTimeFromBuildOffset(-1), certTimeFromBuildOffset(820), rng);
  if (cert.empty()) {
    error = F("Could not sign the HTTPS server certificate.");
    return false;
  }

  String certPem = pemWrap("CERTIFICATE", cert);
  String keyPem;
  if (!encodePrivateKeyPem(serverKey.sk, serverKey.pk, keyPem)) {
    error = F("Could not encode the HTTPS server key.");
    return false;
  }
  if (!writeText(SERVER_CERT_PATH, certPem) ||
      !writeText(SERVER_KEY_PATH, keyPem) ||
      !writeText(TLS_META_PATH, expectedMeta(clean, ip))) {
    error = F("Could not save the HTTPS server certificate.");
    return false;
  }
  return true;
}

// Creates a fresh local root and matching first HTTPS leaf certificate.
bool generateAllMaterial(const String &hostname, const IPAddress &ip, String &error) {
  br_hmac_drbg_context rng;
  initDrbg(rng);

  EcKeyPair rootKey;
  if (!generateKey(rootKey, rng)) {
    error = F("Could not generate the local root key.");
    return false;
  }

  Bytes rootCert = makeCertificate(ROOT_CN, ROOT_CN, rootKey.pk, rootKey.sk, true, hostname, ip,
                                   certTimeFromBuildOffset(-1), certTimeFromBuildOffset(3650), rng);
  if (rootCert.empty()) {
    error = F("Could not sign the local root certificate.");
    return false;
  }

  String rootCertPem = pemWrap("CERTIFICATE", rootCert);
  String rootKeyPem;
  if (!encodePrivateKeyPem(rootKey.sk, rootKey.pk, rootKeyPem)) {
    error = F("Could not encode the local root key.");
    return false;
  }
  if (!writeText(ROOT_CERT_PATH, rootCertPem) || !writeText(ROOT_KEY_PATH, rootKeyPem)) {
    error = F("Could not save the local root certificate.");
    return false;
  }

  return writeServerMaterial(hostname, ip, rootKey.sk, rng, error);
}

// Loads the stored root private key so a new server cert can be signed.
bool loadRootKey(BearSSL::PrivateKey *&key, String &error) {
  String keyPem;
  if (!readText(ROOT_KEY_PATH, keyPem)) {
    error = F("The local root key is missing.");
    return false;
  }
  key = new BearSSL::PrivateKey(keyPem.c_str());
  if (!key || !key->isEC()) {
    if (key) {
      delete key;
      key = nullptr;
    }
    error = F("The local root key could not be read.");
    return false;
  }
  return true;
}

// Regenerates only the leaf cert, preserving the already trusted root.
bool regenerateServerMaterial(const String &hostname, const IPAddress &ip, String &error) {
  BearSSL::PrivateKey *rootKey = nullptr;
  if (!loadRootKey(rootKey, error)) {
    return false;
  }
  br_hmac_drbg_context rng;
  initDrbg(rng);
  bool ok = writeServerMaterial(hostname, ip, *rootKey->getEC(), rng, error);
  delete rootKey;
  return ok;
}

// Extracts the base64 body of a PEM certificate for the Apple profile payload.
String pemBase64Body(const String &pem) {
  String out;
  out.reserve(pem.length());
  bool inBody = false;
  for (size_t i = 0; i < pem.length(); i++) {
    char c = pem[i];
    if (c == '-') {
      int lineEnd = pem.indexOf('\n', i);
      if (lineEnd < 0) {
        break;
      }
      String line = pem.substring(i, lineEnd);
      if (line.startsWith("-----BEGIN ")) {
        inBody = true;
      } else if (line.startsWith("-----END ")) {
        break;
      }
      i = lineEnd;
      continue;
    }
    if (inBody && c != '\n' && c != '\r' && c != ' ' && c != '\t') {
      out += c;
    }
  }
  return out;
}

// Stable profile identifiers are derived from the root cert fingerprint.
String sha256Hex(const String &value) {
  uint8_t digest[32];
  br_sha256_context sha;
  br_sha256_init(&sha);
  br_sha256_update(&sha, value.c_str(), value.length());
  br_sha256_out(&sha, digest);

  static const char hex[] = "0123456789ABCDEF";
  String out;
  out.reserve(64);
  for (uint8_t b : digest) {
    out += hex[b >> 4];
    out += hex[b & 0x0f];
  }
  return out;
}

// Formats deterministic UUID-like strings for the mobileconfig payload.
String uuidFromHex(const String &hex, size_t offset) {
  String raw = hex.substring(offset, offset + 32);
  while (raw.length() < 32) {
    raw += '0';
  }
  return raw.substring(0, 8) + "-" + raw.substring(8, 12) + "-" + raw.substring(12, 16) + "-" +
         raw.substring(16, 20) + "-" + raw.substring(20, 32);
}

}  // namespace

// Ensures a root CA exists and the current leaf cert covers this host/IP pair.
bool ensureLocalTlsMaterial(const String &hostname, const IPAddress &ip, String &error) {
  error = "";
  if (!LittleFS.exists(ROOT_CERT_PATH) || !LittleFS.exists(ROOT_KEY_PATH)) {
    return generateAllMaterial(hostname, ip, error);
  }

  if (serverMaterialMatches(hostname, ip)) {
    return true;
  }

  if (regenerateServerMaterial(hostname, ip, error)) {
    return true;
  }

  LittleFS.remove(ROOT_CERT_PATH);
  LittleFS.remove(ROOT_KEY_PATH);
  LittleFS.remove(SERVER_CERT_PATH);
  LittleFS.remove(SERVER_KEY_PATH);
  LittleFS.remove(TLS_META_PATH);
  return generateAllMaterial(hostname, ip, error);
}

// Loads the PEM certificate and key consumed by BearSSL's HTTPS server.
bool loadLocalTlsServer(String &certPem, String &keyPem, String &error) {
  error = "";
  if (!readText(SERVER_CERT_PATH, certPem) || !readText(SERVER_KEY_PATH, keyPem)) {
    error = F("The HTTPS server certificate has not been generated yet.");
    return false;
  }
  return true;
}

// Loads the root certificate for manual installation on desktop platforms.
bool loadLocalRootCert(String &rootPem, String &error) {
  error = "";
  if (!readText(ROOT_CERT_PATH, rootPem)) {
    error = F("The local root certificate has not been generated yet.");
    return false;
  }
  return true;
}

// Builds the iOS/iPadOS profile downloaded by Safari during setup.
bool buildLocalTlsProfile(String &profile, String &error) {
  String rootPem;
  if (!loadLocalRootCert(rootPem, error)) {
    return false;
  }

  String certData = pemBase64Body(rootPem);
  if (certData.length() == 0) {
    error = F("The local root certificate could not be encoded.");
    return false;
  }

  String fingerprint = sha256Hex(rootPem);
  String suffix = fingerprint.substring(0, 12);
  String certUuid = uuidFromHex(fingerprint, 0);
  String profileUuid = uuidFromHex(fingerprint, 16);

  profile = "";
  profile.reserve(certData.length() + 1600);
  profile += F("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
  profile += F("<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n");
  profile += F("<plist version=\"1.0\"><dict><key>PayloadContent</key><array><dict>");
  profile += F("<key>PayloadCertificateFileName</key><string>Pico Player Local Root CA.cer</string>");
  profile += F("<key>PayloadContent</key><data>");
  profile += certData;
  profile += F("</data><key>PayloadDescription</key><string>Installs this Pico Player device's local root certificate.</string>");
  profile += F("<key>PayloadDisplayName</key><string>Pico Player Local Root CA</string>");
  profile += F("<key>PayloadIdentifier</key><string>local.pico-player.root-ca.");
  profile += suffix;
  profile += F("</string><key>PayloadType</key><string>com.apple.security.root</string><key>PayloadUUID</key><string>");
  profile += certUuid;
  profile += F("</string><key>PayloadVersion</key><integer>1</integer></dict></array>");
  profile += F("<key>PayloadDescription</key><string>Allows Safari to trust this local Pico Player HTTPS page after Full Trust is enabled in Settings.</string>");
  profile += F("<key>PayloadDisplayName</key><string>Pico Player Local Certificate</string>");
  profile += F("<key>PayloadIdentifier</key><string>local.pico-player.profile.");
  profile += suffix;
  profile += F("</string><key>PayloadOrganization</key><string>Pico Player</string><key>PayloadRemovalDisallowed</key><false/>");
  profile += F("<key>PayloadType</key><string>Configuration</string><key>PayloadUUID</key><string>");
  profile += profileUuid;
  profile += F("</string><key>PayloadVersion</key><integer>1</integer></dict></plist>\n");
  return true;
}
