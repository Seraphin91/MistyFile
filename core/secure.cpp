#include "secure.hpp"

#include <cstdio>
#include <cstring>

#include "i18n.hpp"
#include "protocol.hpp"

namespace sb::secure {
namespace {

constexpr int kReplyTimeoutMs = 8000;
constexpr size_t kMaxId = 64;
constexpr size_t kMaxName = 128;
constexpr size_t kMaxMessage = 512;
const char* const kLost = N_("Connection lost while setting up the link");

// Messages de l'association après la présentation.
enum PairMsg : uint8_t { kAnswer = 1, kAccepted = 1, kWrongCode = 2, kEnd = 3 };

// Empreinte de toute la présentation : chaque champ est précédé de sa taille.
class Transcript {
public:
    explicit Transcript(const char* label) { add(label); }
    void add(const std::string& field) {
        uint8_t len[4];
        const auto n = static_cast<uint32_t>(field.size());
        len[0] = static_cast<uint8_t>(n);
        len[1] = static_cast<uint8_t>(n >> 8);
        len[2] = static_cast<uint8_t>(n >> 16);
        len[3] = static_cast<uint8_t>(n >> 24);
        h_.update(len, sizeof(len));
        h_.update(field.data(), field.size());
    }
    Sha256::Digest digest() { return h_.finish(); }
    std::string finish() {
        const auto d = h_.finish();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

private:
    Sha256 h_;
};

std::string bytes(const uint8_t* data, size_t len) { return std::string(reinterpret_cast<const char*>(data), len); }
std::string bytes(const Sha256::Digest& d) { return bytes(d.data(), d.size()); }
crypto::Key toKey(const Sha256::Digest& d) {
    crypto::Key k;
    std::memcpy(k.data(), d.data(), k.size());
    return k;
}
const uint8_t* raw(const std::string& s) { return reinterpret_cast<const uint8_t*>(s.data()); }

// Clé éphémère X25519.
struct Ephemeral {
    uint8_t priv[32] = {};
    uint8_t pub[32] = {};
    ~Ephemeral() { crypto::wipe(priv, sizeof(priv)); }
    bool make() {
        if (!crypto::randomBytes(priv, sizeof(priv))) return false;
        crypto::x25519Base(pub, priv);
        return true;
    }
    std::string pubText() const { return bytes(pub, sizeof(pub)); }
};

bool randomText(std::string& out, size_t len) {
    out.assign(len, '\0');
    return crypto::randomBytes(&out[0], len);
}

bool isZero(const uint8_t v[32]) {
    static const uint8_t zero[32] = {};
    return crypto::equal(v, zero, 32);
}

// Secret commun ; false si la clé de l'autre est invalide (point d'ordre faible).
bool sharedSecret(const uint8_t priv[32], const std::string& peerPub, std::string& out) {
    if (peerPub.size() != 32) return false;
    uint8_t dh[32];
    crypto::x25519(dh, priv, raw(peerPub));
    const bool ok = !isZero(dh);
    out = bytes(dh, sizeof(dh));
    crypto::wipe(dh, sizeof(dh));
    return ok;
}

bool readFixed(Stream& s, std::string& out, size_t len) {
    return readString(s, out, len) && out.size() == len;
}

void writeServerHeader(Stream& s, const Identity& me, Status status, const std::string& message) {
    writeU32(s, kMagic);
    writeU32(s, kVersion);
    writeU8(s, static_cast<uint8_t>(status));
    writeString(s, message.substr(0, kMaxMessage));
    writeString(s, me.id);
    writeString(s, me.name.substr(0, kMaxName));
}

// Côté Switch : en-tête de la réponse du PC.
bool readServerHeader(net::TcpStream& s, Identity& server, Status& status, std::string& message, std::string& err) {
    if (!s.waitReadable(kReplyTimeoutMs)) {
        err = tr("the PC is not responding");
        return false;
    }
    uint32_t magic = 0, version = 0;
    if (!readU32(s, magic)) {
        err = tr("the PC closed the connection (is the PC app too old?)");
        return false;
    }
    if (magic == proto::kMagic || magic == kLegacyMagic) {
        err = tr("the PC app is too old: install MistyFile on the PC");
        return false;
    }
    if (magic != kMagic) {
        err = tr("this is not the MistyFile app");
        return false;
    }
    uint8_t st = 0;
    if (!readU32(s, version) || !readU8(s, st) || !readString(s, message, kMaxMessage) ||
        !readString(s, server.id, kMaxId) || !readString(s, server.name, kMaxName)) {
        err = tr(kLost);
        return false;
    }
    if (version != kVersion) {
        err = trf("incompatible versions (PC: {0}, Switch: {1}): update both apps", version, kVersion);
        return false;
    }
    if (st > static_cast<uint8_t>(Status::BadVersion) || !isValidId(server.id)) {
        err = tr("invalid answer from the PC");
        return false;
    }
    status = static_cast<Status>(st);
    return true;
}

struct SessionKeys {
    crypto::Key prk{};
    net::ChannelKeys clientKeys;  // vue de la Switch
    net::ChannelKeys serverKeys;  // vue du PC
    std::string serverProof, clientProof;
    ~SessionKeys() {
        crypto::wipe(prk.data(), prk.size());
        crypto::wipe(&clientKeys, sizeof(clientKeys));
        crypto::wipe(&serverKeys, sizeof(serverKeys));
    }
};

void deriveSession(const crypto::Key& pairingKey, const std::string& dh, const std::string& transcript,
                   SessionKeys& out) {
    out.prk = toKey(crypto::hmac(pairingKey, dh + transcript));
    auto sub = [&](const char* label) { return toKey(crypto::hmac(out.prk, label)); };
    const crypto::Key c2s = sub("c2s key"), s2c = sub("s2c key");
    out.clientKeys = {c2s, s2c};
    out.serverKeys = {s2c, c2s};
    out.serverProof = bytes(crypto::hmac(out.prk, "server proof"));
    out.clientProof = bytes(crypto::hmac(out.prk, "client proof"));
}

std::string sessionTranscript(const ClientHello& hello, const Identity& server, const std::string& serverEph,
                              const std::string& serverNonce) {
    Transcript t("MistyFile/5 session");
    t.add(hello.client.id);
    t.add(hello.client.name);
    t.add(hello.eph);
    t.add(hello.nonce);
    t.add(server.id);
    t.add(server.name);
    t.add(serverEph);
    t.add(serverNonce);
    return t.finish();
}

void writeClientHeader(Stream& s, Kind kind, const Identity& me) {
    writeU32(s, kMagic);
    writeU32(s, kVersion);
    writeU8(s, static_cast<uint8_t>(kind));
    writeString(s, me.id);
    writeString(s, me.name.substr(0, kMaxName));
}

}  // namespace

std::string newId() {
    uint8_t raw[16];
    if (!crypto::randomBytes(raw, sizeof(raw))) return "";
    return crypto::toHex(raw, sizeof(raw));
}

bool isValidId(const std::string& id) {
    if (id.size() != 32) return false;
    for (char c : id) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

std::string newPairingCode() {
    // Tirage uniforme : on rejette les valeurs qui biaiseraient le modulo.
    for (;;) {
        uint32_t v = 0;
        if (!crypto::randomBytes(&v, sizeof(v))) return "";
        if (v >= 4294000000u) continue;  // multiple de 10^6
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%06u", static_cast<unsigned>(v % 1000000u));
        return buf;
    }
}

std::string normalizeCode(const std::string& typed) {
    std::string digits;
    for (char c : typed) {
        if (c >= '0' && c <= '9') digits.push_back(c);
    }
    return digits.size() == static_cast<size_t>(kCodeDigits) ? digits : "";
}

std::string formatCode(const std::string& code) {
    return code.size() == 6 ? code.substr(0, 3) + " " + code.substr(3) : code;
}

// ================================================================= PC

bool readClientHello(net::TcpStream& s, const Identity& me, ClientHello& out, std::string& err) {
    if (!s.waitReadable(5000)) {
        err = tr("no link request received");
        return false;
    }
    uint32_t magic = 0;
    if (!readU32(s, magic)) {
        err = tr(kLost);
        return false;
    }
    if (magic == proto::kMagic) {
        // Ancienne app Switch (protocole 3) : elle attend la présentation du PC et
        // affichera elle-même "versions incompatibles".
        writeU32(s, proto::kMagic);
        writeU32(s, kVersion);
        writeString(s, me.name.substr(0, kMaxName));
        s.flush();
        err = tr("old app on the Switch: install MistyFile on the Switch");
        return false;
    }
    if (magic == kLegacyMagic) {
        // NimbusNX (protocole 4) : réponse dans son format, elle affiche "versions incompatibles".
        writeU32(s, kLegacyMagic);
        writeU32(s, kVersion);
        writeU8(s, static_cast<uint8_t>(Status::BadVersion));
        writeString(s, tr("Install MistyFile on the Switch (the new version of NimbusNX)"));
        writeString(s, me.id);
        writeString(s, me.name.substr(0, kMaxName));
        s.flush();
        err = tr("old app (NimbusNX) on the Switch: install MistyFile on the Switch");
        return false;
    }
    if (magic != kMagic) {
        err = tr("this is not the MistyFile app");
        return false;
    }
    uint32_t version = 0;
    if (!readU32(s, version)) {
        err = tr(kLost);
        return false;
    }
    if (version != kVersion) {
        refuse(s, me, Status::BadVersion,
               trf("incompatible versions (PC: {0}, Switch: {1}): update both apps", kVersion, version));
        err = trf("incompatible Switch app version ({0})", version);
        return false;
    }
    uint8_t kind = 0;
    if (!readU8(s, kind) || !readString(s, out.client.id, kMaxId) || !readString(s, out.client.name, kMaxName)) {
        err = tr(kLost);
        return false;
    }
    if (!isValidId(out.client.id)) {
        err = tr("invalid Switch ID");
        return false;
    }
    if (kind == static_cast<uint8_t>(Kind::Session)) {
        out.kind = Kind::Session;
        if (!readFixed(s, out.eph, 32) || !readFixed(s, out.nonce, 32)) {
            err = tr(kLost);
            return false;
        }
    } else if (kind == static_cast<uint8_t>(Kind::Pair)) {
        out.kind = Kind::Pair;
        if (!readFixed(s, out.nonce, 32)) {
            err = tr(kLost);
            return false;
        }
    } else {
        err = tr("unknown request");
        return false;
    }
    return true;
}

void refuse(net::TcpStream& s, const Identity& me, Status status, const std::string& message) {
    writeServerHeader(s, me, status, message);
    s.flush();
}

bool acceptSession(net::TcpStream& s, const ClientHello& hello, const Identity& me, const crypto::Key& key,
                   std::string& err) {
    Ephemeral eph;
    std::string nonce;
    if (!eph.make() || !randomText(nonce, 32)) {
        err = tr("system random generator unavailable");
        return false;
    }
    std::string dh;
    if (!sharedSecret(eph.priv, hello.eph, dh)) {
        err = tr("invalid Switch key");
        return false;
    }
    SessionKeys keys;
    const Identity shown{me.id, me.name.substr(0, kMaxName)};
    deriveSession(key, dh, sessionTranscript(hello, shown, eph.pubText(), nonce), keys);
    crypto::wipe(&dh[0], dh.size());

    writeServerHeader(s, me, Status::Ok, "");
    writeString(s, eph.pubText());
    writeString(s, nonce);
    writeString(s, keys.serverProof);
    if (!s.flush()) {
        err = tr(kLost);
        return false;
    }
    std::string proof;
    if (!s.waitReadable(kReplyTimeoutMs) || !readFixed(s, proof, 32)) {
        err = tr("the Switch did not answer");
        return false;
    }
    if (!crypto::equal(proof.data(), keys.clientProof.data(), 32)) {
        err = tr("invalid proof from the Switch (different pairing key)");
        return false;
    }
    s.startEncryption(keys.serverKeys);
    return true;
}

// ================================================================= Switch

Result openSession(net::TcpStream& s, const Identity& me, const KeyLookup& keyFor, Identity& server,
                   std::string& err) {
    ClientHello hello;
    hello.kind = Kind::Session;
    hello.client = {me.id, me.name.substr(0, kMaxName)};
    Ephemeral eph;
    if (!eph.make() || !randomText(hello.nonce, 32)) {
        err = tr("system random generator unavailable");
        return Result::Error;
    }
    hello.eph = eph.pubText();
    writeClientHeader(s, Kind::Session, me);
    writeString(s, hello.eph);
    writeString(s, hello.nonce);
    if (!s.flush()) {
        err = tr(kLost);
        return Result::Error;
    }
    Status status = Status::Ok;
    std::string message;
    if (!readServerHeader(s, server, status, message, err)) return Result::Error;
    if (status == Status::NotPaired) return Result::NotPaired;
    if (status != Status::Ok) {
        err = message.empty() ? std::string(tr("the PC refused the connection")) : message;
        return Result::Refused;
    }
    std::string serverEph, serverNonce, serverProof;
    if (!readFixed(s, serverEph, 32) || !readFixed(s, serverNonce, 32) || !readFixed(s, serverProof, 32)) {
        err = tr(kLost);
        return Result::Error;
    }
    crypto::Key key{};
    if (!keyFor || !keyFor(server.id, key)) return Result::NotPaired;
    std::string dh;
    if (!sharedSecret(eph.priv, serverEph, dh)) {
        err = tr("invalid PC key");
        return Result::Error;
    }
    SessionKeys keys;
    deriveSession(key, dh, sessionTranscript(hello, server, serverEph, serverNonce), keys);
    crypto::wipe(&dh[0], dh.size());
    crypto::wipe(key.data(), key.size());
    if (!crypto::equal(serverProof.data(), keys.serverProof.data(), 32)) {
        err = tr("the PC does not have the right pairing key");
        return Result::WrongKey;
    }
    writeString(s, keys.clientProof);
    if (!s.flush()) {
        err = tr(kLost);
        return Result::Error;
    }
    s.startEncryption(keys.clientKeys);
    return Result::Ok;
}

// ================================================================= Association (CPace)
// Chaque échange : g = Elligator2(H(code, identités, aléas)), le PC envoie Ya = ya·g,
// la Switch Yb = yb·g ; K = ya·Yb = yb·Ya. Sans le bon code, g est un autre point et
// les secrets diffèrent : l'attaquant ne peut tester qu'un code par échange.

Pairing::~Pairing() {
    crypto::wipe(secret_, sizeof(secret_));
    crypto::wipe(isk_.data(), isk_.size());
    crypto::wipe(key_.data(), key_.size());
    if (!code_.empty()) crypto::wipe(&code_[0], code_.size());
}

bool Pairing::deriveGenerator(const std::string& code, uint8_t g[32]) const {
    Transcript t("MistyFile/5 CPace generator");
    t.add(code);
    t.add(client_.id);
    t.add(client_.name);
    t.add(serverIdent_.id);
    t.add(serverIdent_.name);
    t.add(clientNonce_);
    t.add(serverNonce_);
    auto h = t.digest();
    crypto::elligator2(g, h.data());
    crypto::wipe(h.data(), h.size());
    return !isZero(g);
}

bool Pairing::deriveKeys(const uint8_t shared[32], const std::string& clientShare, const std::string& serverShare) {
    Transcript t("MistyFile/5 pairing");
    t.add(client_.id);
    t.add(client_.name);
    t.add(serverIdent_.id);
    t.add(serverIdent_.name);
    t.add(clientNonce_);
    t.add(serverNonce_);
    t.add(serverShare);
    t.add(clientShare);
    const std::string transcript = t.finish();
    isk_ = toKey(crypto::hmac(shared, 32, transcript));
    return true;
}

bool Pairing::newRound(std::string& err) {
    if (!randomText(serverNonce_, 32) || !crypto::randomBytes(secret_, sizeof(secret_))) {
        err = tr("system random generator unavailable");
        return false;
    }
    uint8_t g[32], share[32];
    if (!deriveGenerator(code_, g)) {
        err = tr("invalid code");
        return false;
    }
    crypto::x25519(share, secret_, g);
    share_ = bytes(share, sizeof(share));
    crypto::wipe(g, sizeof(g));
    return true;
}

bool Pairing::sendRound(net::TcpStream& s) {
    writeString(s, serverNonce_);
    writeString(s, share_);
    writeU8(s, static_cast<uint8_t>(triesLeft_));
    return s.flush();
}

bool Pairing::readRound(net::TcpStream& s, std::string& err) {
    uint8_t tries = 0;
    if (!readFixed(s, serverNonce_, 32) || !readFixed(s, share_, 32) || !readU8(s, tries) || tries == 0 ||
        tries > kMaxCodeTries) {
        err = tr(kLost);
        return false;
    }
    triesLeft_ = tries;
    return true;
}

// ----- Switch

bool Pairing::startClient(net::TcpStream& s, const Identity& me, std::string& err) {
    server_ = false;
    client_ = {me.id, me.name.substr(0, kMaxName)};
    if (!randomText(clientNonce_, 32)) {
        err = tr("system random generator unavailable");
        return false;
    }
    writeClientHeader(s, Kind::Pair, me);
    writeString(s, clientNonce_);
    if (!s.flush()) {
        err = tr(kLost);
        return false;
    }
    Status status = Status::Ok;
    std::string message;
    if (!readServerHeader(s, serverIdent_, status, message, err)) return false;
    peer_ = serverIdent_;
    if (status != Status::Ok) {
        err = message.empty() ? std::string(tr("the PC refused the pairing")) : message;
        return false;
    }
    return readRound(s, err);
}

int Pairing::finishClient(net::TcpStream& s, const std::string& typed, std::string& err) {
    // Le PC a pu mettre fin pendant la saisie (refus, délai) : on le lit avant d'envoyer.
    if (s.waitReadable(0)) {
        uint8_t msg = 0;
        std::string text;
        if (readU8(s, msg) && msg == kEnd && readString(s, text, kMaxMessage)) {
            err = text;
        } else {
            err = tr("the PC ended the pairing");
        }
        return -1;
    }
    const std::string code = normalizeCode(typed);
    if (code.empty()) {
        err = tr("The code has 6 digits.");
        return 0;
    }
    uint8_t g[32], yb[32], share[32], k[32];
    if (!crypto::randomBytes(yb, sizeof(yb))) {
        err = tr("system random generator unavailable");
        return -1;
    }
    const bool ok = deriveGenerator(code, g);
    crypto::x25519(share, yb, g);
    crypto::x25519(k, yb, raw(share_));
    crypto::wipe(yb, sizeof(yb));
    crypto::wipe(g, sizeof(g));
    if (!ok || isZero(k)) {
        crypto::wipe(k, sizeof(k));
        err = tr("invalid answer from the PC");
        return -1;
    }
    const std::string myShare = bytes(share, sizeof(share));
    deriveKeys(k, myShare, share_);
    crypto::wipe(k, sizeof(k));
    writeU8(s, kAnswer);
    writeString(s, myShare);
    writeString(s, bytes(crypto::hmac(isk_, "client confirm")));
    if (!s.flush()) {
        err = tr("the PC ended the pairing");
        return -1;
    }
    if (!s.waitReadable(kReplyTimeoutMs)) {
        err = tr("the PC is not responding");
        return -1;
    }
    uint8_t reply = 0;
    if (!readU8(s, reply)) {
        err = tr("the PC ended the pairing");
        return -1;
    }
    if (reply == kAccepted) {
        std::string tag;
        const auto expected = crypto::hmac(isk_, "server confirm");
        if (!readFixed(s, tag, 32) || !crypto::equal(tag.data(), expected.data(), 32)) {
            err = tr("invalid answer from the PC");
            return -1;
        }
        key_ = toKey(crypto::hmac(isk_, "pairing key"));
        return 1;
    }
    if (reply == kWrongCode) {
        if (!readRound(s, err)) return -1;
        err = trn("Wrong code. {0} try left.", "Wrong code. {0} tries left.", triesLeft_);
        return 0;
    }
    if (reply == kEnd && readString(s, err, kMaxMessage)) return -1;
    err = tr("invalid answer from the PC");
    return -1;
}

// ----- PC

bool Pairing::startServer(net::TcpStream& s, const ClientHello& hello, const Identity& me, const std::string& code,
                          int triesLeft, std::string& err) {
    server_ = true;
    triesLeft_ = triesLeft < 1 ? 1 : (triesLeft > kMaxCodeTries ? kMaxCodeTries : triesLeft);
    client_ = hello.client;
    serverIdent_ = {me.id, me.name.substr(0, kMaxName)};
    peer_ = hello.client;
    clientNonce_ = hello.nonce;
    code_ = normalizeCode(code);
    if (code_.empty()) {
        err = tr("invalid code");
        return false;
    }
    if (!newRound(err)) return false;
    writeServerHeader(s, me, Status::Ok, "");
    if (!sendRound(s)) {
        err = tr(kLost);
        return false;
    }
    return true;
}

int Pairing::pollServer(net::TcpStream& s, int timeoutMs, std::string& err) {
    if (!s.waitReadable(timeoutMs)) return 0;
    uint8_t msg = 0;
    std::string share, tag;
    if (!readU8(s, msg) || msg != kAnswer) {
        err = tr("cancelled on the Switch");
        return -1;
    }
    if (!readFixed(s, share, 32) || !readFixed(s, tag, 32)) {
        err = tr(kLost);
        return -1;
    }
    uint8_t k[32];
    crypto::x25519(k, secret_, raw(share));
    crypto::wipe(secret_, sizeof(secret_));
    if (isZero(k)) return 2;
    deriveKeys(k, share, share_);
    crypto::wipe(k, sizeof(k));
    const auto expected = crypto::hmac(isk_, "client confirm");
    if (!crypto::equal(tag.data(), expected.data(), 32)) return 2;
    key_ = toKey(crypto::hmac(isk_, "pairing key"));
    return 1;
}

bool Pairing::confirm(net::TcpStream& s) {
    writeU8(s, kAccepted);
    writeString(s, bytes(crypto::hmac(isk_, "server confirm")));
    return s.flush();
}

bool Pairing::retry(net::TcpStream& s, int triesLeft, std::string& err) {
    triesLeft_ = triesLeft;
    if (!newRound(err)) return false;
    writeU8(s, kWrongCode);
    if (!sendRound(s)) {
        err = tr(kLost);
        return false;
    }
    return true;
}

void Pairing::fail(net::TcpStream& s, const std::string& message) {
    writeU8(s, kEnd);
    writeString(s, message.substr(0, kMaxMessage));
    s.flush();
}

}  // namespace sb::secure
