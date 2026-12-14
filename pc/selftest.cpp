// Test automatique de bout en bout : le moteur de l'app PC et une fausse Switch
// tournent dans le même processus et se parlent par le réseau (127.0.0.1).
//
//   mistyfile-selftest <dossier de travail vide>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <thread>

#include "agent.hpp"
#include "config.hpp"
#include "control_server.hpp"
#include "controller.hpp"
#include "crypto.hpp"
#include "ds_media.hpp"
#include "engine.hpp"
#include "fake_backend.hpp"
#include "fs_tree.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "jpeg.hpp"
#include "net.hpp"
#include "pc_util.hpp"
#include "png.hpp"
#include "protocol.hpp"
#include "qr.hpp"
#include "remote_model.hpp"
#include "secure.hpp"
#include "selftest_cloud.hpp"
#include "sync.hpp"
#include "tree.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

using namespace sb;
namespace fs = std::filesystem;

namespace {

int g_failures = 0;

// Ports des tests : différents de ceux de l'app, qui peut rester ouverte.
const proto::Ports kPorts = proto::Ports::fromBase(47920);
const proto::Ports kCtlPorts = proto::Ports::fromBase(47940);

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  OK     " : "  ECHEC  ") << what << std::endl;
    if (!ok) ++g_failures;
}

void writeFile(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
}

std::string randomData(size_t n, unsigned seed) {
    std::mt19937 rng(seed);
    std::string out(n, '\0');
    for (auto& c : out) c = static_cast<char>(rng());
    return out;
}

std::string dirHash(const fs::path& dir) {
    Sha256::Digest d{};
    std::vector<Entry> entries;
    std::string err;
    return pc::hashDir(dir, d, entries, err) ? Sha256::toHex(d) : "erreur: " + err;
}

size_t countSubdirs(const fs::path& dir) {
    std::error_code ec;
    size_t n = 0;
    for (const auto& item : fs::directory_iterator(dir, ec)) n += item.is_directory() ? 1 : 0;
    return n;
}

std::string unhex(const std::string& hex) {
    std::string out(hex.size() / 2, '\0');
    crypto::fromHex(hex, reinterpret_cast<uint8_t*>(&out[0]), out.size());
    return out;
}

std::string hexOf(const void* data, size_t len) { return crypto::toHex(static_cast<const uint8_t*>(data), len); }

const uint8_t* bytes(const std::string& s) { return reinterpret_cast<const uint8_t*>(s.data()); }

// Clé d'association connue de la Switch pour un PC donné.
secure::KeyLookup keyOf(const std::string& pcId, const crypto::Key& key) {
    return [pcId, key](const std::string& id, crypto::Key& out) {
        if (id != pcId) return false;
        out = key;
        return true;
    };
}

crypto::Key randomKey() {
    crypto::Key k{};
    crypto::randomBytes(k.data(), k.size());
    return k;
}

// Fausse Switch dans un thread (déjà associée : identité + clé). abortAfter : coupe la
// connexion au milieu d'un transfert.
class FakeSwitch {
public:
    FakeSwitch(pc::FakeBackend& backend, const proto::Ports& ports, secure::Identity me, secure::KeyLookup keyFor)
        : backend_(backend), ports_(ports), me_(std::move(me)), keyFor_(std::move(keyFor)) {}
    ~FakeSwitch() { stop(); }

    void start(const std::string& abortLabel = "") {
        abortLabel_ = abortLabel;
        thread_ = std::thread([this] { run(); });
    }
    void stop() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        stop_ = false;
    }
    bool ended() const { return ended_; }  // connexion fermée (par le PC ou par stop)

private:
    void run() {
        struct Ended {
            std::atomic<bool>& flag;
            ~Ended() { flag = true; }
        } ended{ended_};
        std::string err;
        auto conn = net::TcpStream::connectTo("127.0.0.1", ports_.tcp, err);
        secure::Identity server;
        if (!conn || secure::openSession(*conn, me_, keyFor_, server, err) != secure::Result::Ok) return;
        agent::Hooks hooks;
        net::TcpStream* raw = conn.get();
        const std::string abortLabel = abortLabel_;
        hooks.progress = [raw, abortLabel](const std::string& label) -> Progress {
            if (label != abortLabel) return nullptr;
            return [raw](uint64_t done, uint64_t total) {
                if (total && done > total / 2) raw->abort();  // coupure brutale à mi-chemin
            };
        };
        while (!stop_) {
            if (!conn->waitReadable(50)) continue;
            proto::Request req;
            if (!proto::recvRequest(*conn, req)) return;
            if (!agent::handleRequest(*conn, backend_, req, hooks)) return;
        }
    }

    pc::FakeBackend& backend_;
    proto::Ports ports_;
    secure::Identity me_;
    secure::KeyLookup keyFor_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> ended_{false};
    std::string abortLabel_;
};

// Vecteurs de test officiels : la crypto fait exactement ce que disent les normes.
void testCrypto() {
    std::cout << "Cryptographie (vecteurs officiels)" << std::endl;
    const auto mac = crypto::hmac("Jefe", 4, "what do ya want for nothing?");
    check(hexOf(mac.data(), mac.size()) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
          "HMAC-SHA256 (RFC 4231, cas 2)");

    auto x25519 = [](const std::string& scalar, const std::string& point) {
        uint8_t out[32];
        crypto::x25519(out, bytes(scalar), bytes(point));
        return hexOf(out, 32);
    };
    check(x25519(unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4"),
                 unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")) ==
              "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552",
          "X25519 (RFC 7748, 5.2)");
    const std::string alice = unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    const std::string bob = unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    uint8_t alicePub[32], bobPub[32];
    crypto::x25519Base(alicePub, bytes(alice));
    crypto::x25519Base(bobPub, bytes(bob));
    check(hexOf(alicePub, 32) == "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a" &&
              hexOf(bobPub, 32) == "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
          "X25519 : cles publiques (RFC 7748, 6.1)");
    const std::string shared = "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742";
    check(x25519(alice, std::string(reinterpret_cast<char*>(bobPub), 32)) == shared &&
              x25519(bob, std::string(reinterpret_cast<char*>(alicePub), 32)) == shared,
          "X25519 : meme secret des deux cotes (RFC 7748, 6.1)");

    uint8_t key[32];
    for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(i);
    const std::string nonce = unhex("000000000000004a00000000");
    const std::string text =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen "
        "would be it.";
    std::string enc(text.size(), '\0'), dec(text.size(), '\0');
    crypto::chacha20(key, bytes(nonce), 1, bytes(text), reinterpret_cast<uint8_t*>(&enc[0]), text.size());
    crypto::chacha20(key, bytes(nonce), 1, bytes(enc), reinterpret_cast<uint8_t*>(&dec[0]), enc.size());
    check(hexOf(enc.data(), 16) == "6e2e359a2568f98041ba0728dd0d6981" && hexOf(enc.data() + 96, 18) ==
              "5af90bbf74a35be6b40b8eedf2785e42874d",
          "ChaCha20 (RFC 8439, 2.4.2)");
    check(dec == text, "ChaCha20 : dechiffrement");

    // Plusieurs blocs à la fois (chemin vectoriel) : même résultat qu'octet par octet.
    {
        const std::string long1 = randomData(1000, 7);
        std::string whole(long1.size(), '\0'), pieces(long1.size(), '\0');
        crypto::chacha20(key, bytes(nonce), 5, bytes(long1), reinterpret_cast<uint8_t*>(&whole[0]), long1.size());
        for (size_t off = 0; off < long1.size(); off += 64) {
            const size_t n = std::min<size_t>(64, long1.size() - off);
            crypto::chacha20(key, bytes(nonce), static_cast<uint32_t>(5 + off / 64), bytes(long1) + off,
                             reinterpret_cast<uint8_t*>(&pieces[off]), n);
        }
        check(whole == pieces, "ChaCha20 : 4 blocs a la fois = bloc par bloc");
    }

    {
        const std::string pkey = unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b");
        const std::string msg = "Cryptographic Forum Research Group";
        uint8_t tag[16];
        crypto::poly1305(tag, bytes(pkey), bytes(msg), msg.size());
        check(hexOf(tag, 16) == "a8061dc1305136c6c22b8baf0c0127a9", "Poly1305 (RFC 8439, 2.5.2)");
        crypto::poly1305For32Bits(tag, bytes(pkey), bytes(msg), msg.size());
        check(hexOf(tag, 16) == "a8061dc1305136c6c22b8baf0c0127a9", "Poly1305 de la 3DS (RFC 8439, 2.5.2)");

        // Cas limites de la RFC 8439 (annexe A.3) : retenues et réduction modulo 2^130 - 5.
        const struct {
            const char *key, *data, *tag;
        } kEdge[] = {
            {"0200000000000000000000000000000000000000000000000000000000000000", "ffffffffffffffffffffffffffffffff",
             "03000000000000000000000000000000"},
            {"02000000000000000000000000000000ffffffffffffffffffffffffffffffff", "02000000000000000000000000000000",
             "03000000000000000000000000000000"},
            {"0100000000000000000000000000000000000000000000000000000000000000",
             "fffffffffffffffffffffffffffffffff0ffffffffffffffffffffffffffffff11000000000000000000000000000000",
             "05000000000000000000000000000000"},
            {"0100000000000000000000000000000000000000000000000000000000000000",
             "fffffffffffffffffffffffffffffffffbfefefefefefefefefefefefefefefe01010101010101010101010101010101",
             "00000000000000000000000000000000"},
            {"0200000000000000000000000000000000000000000000000000000000000000", "fdffffffffffffffffffffffffffffff",
             "faffffffffffffffffffffffffffffff"},
            {"0100000000000000040000000000000000000000000000000000000000000000",
             "e33594d7505e43b900000000000000003394d7505e4379cd01000000000000000000000000000000000000000000000001000000000000000000000000000000",
             "14000000000000005500000000000000"},
            {"0100000000000000040000000000000000000000000000000000000000000000",
             "e33594d7505e43b900000000000000003394d7505e4379cd010000000000000000000000000000000000000000000000",
             "13000000000000000000000000000000"},
        };
        bool edges = true, same = true;
        for (const auto& e : kEdge) {
            const std::string k = unhex(e.key), d = unhex(e.data);
            uint8_t a[16], b[16];
            crypto::poly1305(a, bytes(k), bytes(d), d.size());
            crypto::poly1305For32Bits(b, bytes(k), bytes(d), d.size());
            edges = edges && hexOf(a, 16) == e.tag && hexOf(b, 16) == e.tag;
        }
        check(edges, "Poly1305 : cas limites (RFC 8439, A.3), calcul du PC et de la 3DS");
        for (size_t n = 0; n < 600; ++n) {
            const std::string k = randomData(32, static_cast<unsigned>(n + 1)), d = randomData(n, static_cast<unsigned>(n + 700));
            uint8_t a[16], b[16];
            crypto::poly1305(a, bytes(k), bytes(d), d.size());
            crypto::poly1305For32Bits(b, bytes(k), bytes(d), d.size());
            same = same && std::memcmp(a, b, 16) == 0;
        }
        check(same, "Poly1305 : le calcul de la 3DS donne toujours celui du PC (600 messages)");
    }
    {
        const std::string akey = unhex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
        const std::string anonce = unhex("070000004041424344454647");
        const std::string aad = unhex("50515253c0c1c2c3c4c5c6c7");
        const std::string plain = text;
        std::string cipher(plain.size(), '\0');
        uint8_t tag[16];
        crypto::aeadSeal(bytes(akey), bytes(anonce), bytes(aad), aad.size(), bytes(plain), plain.size(),
                         reinterpret_cast<uint8_t*>(&cipher[0]), tag);
        check(hexOf(cipher.data(), cipher.size()) ==
                      "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb69da92728b"
                      "1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7b"
                      "c3ff4def08e4b7a9de576d26586cec64b6116" &&
                  hexOf(tag, 16) == "1ae10b594f09e26a7e902ecbd0600691",
              "ChaCha20-Poly1305 (RFC 8439, 2.8.2)");
        std::string opened(cipher.size(), '\0');
        const bool okOpen = crypto::aeadOpen(bytes(akey), bytes(anonce), bytes(aad), aad.size(), bytes(cipher),
                                             cipher.size(), tag, reinterpret_cast<uint8_t*>(&opened[0]));
        cipher[3] = static_cast<char>(cipher[3] ^ 0x10);
        const bool badOpen = crypto::aeadOpen(bytes(akey), bytes(anonce), bytes(aad), aad.size(), bytes(cipher),
                                              cipher.size(), tag, reinterpret_cast<uint8_t*>(&opened[0]));
        check(okOpen && opened == plain && !badOpen, "ChaCha20-Poly1305 : ouverture, et refus d'un bit modifie");
    }

    // Elligator 2 (RFC 9380, annexe J.4.2 : u donné en grand-boutiste, Q.x attendu).
    auto ell2 = [](const std::string& uBigEndianHex) {
        std::string u = unhex(uBigEndianHex);
        std::reverse(u.begin(), u.end());
        uint8_t x[32];
        crypto::elligator2(x, bytes(u));
        std::reverse(x, x + 32);
        return hexOf(x, 32);
    };
    check(ell2("608d892b641f0328523802a6603427c26e55e6f27e71a91a478148d45b5093cd") ==
                  "51125222da5e763d97f3c10fcc92ea6860b9ccbbd2eb1285728f566721c1e65b" &&
              ell2("46f5b22494bfeaa7f232cc8d054be68561af50230234d7d1d63d1d9abeca8da5") ==
                  "7d56d1e08cb0ccb92baf069c18c49bb5a0dcd927eff8dcf75ca921ef7f3e6eeb",
          "Elligator 2 (RFC 9380, J.4.2)");

    // SHA-256 accéléré (si le processeur sait le faire) = SHA-256 logiciel.
    {
        const std::string data = randomData(100003, 3);
        auto digestOf = [&](bool hw) {
            Sha256::setAcceleration(hw);
            Sha256 h;
            h.update(data.data(), 7);
            h.update(data.data() + 7, data.size() - 7);
            return Sha256::toHex(h.finish());
        };
        const std::string soft = digestOf(false), fast = digestOf(true);
        Sha256 abc;
        abc.update("abc", 3);
        check(Sha256::toHex(abc.finish()) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "SHA-256 (FIPS 180-2, \"abc\")");
        const std::string accel = Sha256::acceleration();
        check(soft == fast, "SHA-256 " + (accel.empty() ? std::string("logiciel (pas d'acceleration sur ce PC)")
                                                        : "accelere (" + accel + ") = logiciel"));
    }

    const std::string a = secure::newId(), b = secure::newId();
    check(secure::isValidId(a) && secure::isValidId(b) && a != b, "identifiants aleatoires (" + a + ")");
    check(net::isLocalAddress("192.168.1.20") && net::isLocalAddress("10.0.0.5") &&
              net::isLocalAddress("172.20.1.1") && net::isLocalAddress("127.0.0.1"),
          "adresses du reseau local acceptees");
    check(!net::isLocalAddress("8.8.8.8") && !net::isLocalAddress("172.32.0.1") &&
              !net::isLocalAddress("100.64.0.1") && !net::isLocalAddress("") && !net::isLocalAddress("nimbus.example"),
          "adresses d'Internet refusees");
}

// Liaison chiffrée : un espion ne voit rien, un message modifié ou rejoué est refusé.
void testChannel(uint16_t port) {
    std::cout << "Liaison chiffree" << std::endl;
    std::string err;
    net::TcpServer srv;
    check(srv.listen("127.0.0.1", port, err), "ecoute locale " + err);
    auto connect = [&](std::unique_ptr<net::TcpStream>& a, std::unique_ptr<net::TcpStream>& b) {
        a = net::TcpStream::connectTo("127.0.0.1", port, err);
        b = a ? srv.accept(err, 3000) : nullptr;
        return a && b;
    };
    net::ChannelKeys ck;
    ck.sendKey = randomKey();
    ck.recvKey = randomKey();
    net::ChannelKeys sk;
    sk.sendKey = ck.recvKey;
    sk.recvKey = ck.sendKey;

    std::unique_ptr<net::TcpStream> c, s;
    if (!connect(c, s)) return check(false, "connexion locale " + err);
    c->startEncryption(ck);
    s->startEncryption(sk);
    const std::string big = randomData(300000, 31);
    auto reader = std::async(std::launch::async, [&] {
        std::string got(big.size(), '\0');
        return s->readAll(&got[0], got.size()) ? got : std::string();
    });
    const bool sent = c->writeAll(big.data(), big.size()) && c->flush();
    check(sent && reader.get() == big, "300 Ko chiffres puis dechiffres a l'identique");
    const std::string answer = "reponse du PC";
    std::string back(answer.size(), '\0');
    check(s->writeAll(answer.data(), answer.size()) && s->flush() && c->readAll(&back[0], back.size()) &&
              back == answer,
          "dans l'autre sens aussi");

    // Ce qu'un espion du réseau voit passer.
    std::unique_ptr<net::TcpStream> sender, spy;
    if (!connect(sender, spy)) return check(false, "connexion locale " + err);
    sender->startEncryption(ck);
    const std::string secret = "save secrete : 9999 rubis";
    sender->writeAll(secret.data(), secret.size());
    sender->flush();
    uint8_t header[4] = {};
    std::string record;
    if (spy->readAll(header, 4)) {
        const uint32_t len = header[0] | (header[1] << 8) | (header[2] << 16) | (static_cast<uint32_t>(header[3]) << 24);
        record.assign(reinterpret_cast<char*>(header), 4);
        record.resize(4 + len + 16);
        if (len > 1000 || !spy->readAll(&record[4], len + 16)) record.clear();
    }
    check(!record.empty() && record.find("rubis") == std::string::npos && record.find("save") == std::string::npos,
          "un espion du reseau ne voit que des octets illisibles");

    // Le message intercepté, renvoyé tel quel puis une 2e fois (rejeu).
    std::unique_ptr<net::TcpStream> forger, victim;
    if (!connect(forger, victim)) return check(false, "connexion locale " + err);
    victim->startEncryption(sk);
    forger->writeAll(record.data(), record.size());
    forger->writeAll(record.data(), record.size());
    forger->flush();
    std::string got(secret.size(), '\0');
    check(victim->readAll(&got[0], got.size()) && got == secret, "message transmis tel quel : lu normalement");
    check(!victim->readAll(&got[0], got.size()), "meme message rejoue : refuse, connexion coupee");

    // Un seul bit modifié.
    std::unique_ptr<net::TcpStream> forger2, victim2;
    if (!connect(forger2, victim2)) return check(false, "connexion locale " + err);
    victim2->startEncryption(sk);
    std::string tampered = record;
    if (tampered.size() > 4) tampered[4] = static_cast<char>(tampered[4] ^ 0x01);
    forger2->writeAll(tampered.data(), tampered.size());
    forger2->flush();
    check(!victim2->readAll(&got[0], got.size()), "message modifie (1 bit) : refuse, connexion coupee");
}

// Vitesse (pour information) : chiffrement, empreintes et liaison chiffrée sur ce PC.
void testSpeed(uint16_t port) {
    std::cout << "Vitesse (sur ce PC)" << std::endl;
    using Clock = std::chrono::steady_clock;
    auto mbps = [](size_t bytes, Clock::duration d) {
        const double s = std::chrono::duration<double>(d).count();
        return s > 0 ? static_cast<int>(static_cast<double>(bytes) / s / (1024.0 * 1024.0)) : 0;
    };
    const size_t n = 64u << 20;
    std::vector<uint8_t> data(n, 0x5a), out(n);
    uint8_t key[32] = {1}, nonce[12] = {}, tag[16];
    auto t0 = Clock::now();
    crypto::aeadSeal(key, nonce, nullptr, 0, data.data(), n, out.data(), tag);
    const int aead = mbps(n, Clock::now() - t0);
    auto hashSpeed = [&](bool hw) {
        Sha256::setAcceleration(hw);
        const auto t = Clock::now();
        Sha256 h;
        h.update(data.data(), n);
        h.finish();
        return mbps(n, Clock::now() - t);
    };
    const int shaSoft = hashSpeed(false), shaFast = hashSpeed(true);
    std::cout << "  INFO   ChaCha20-Poly1305 : " << aead << " Mo/s" << std::endl;
    std::cout << "  INFO   SHA-256 : " << shaSoft << " Mo/s logiciel, " << shaFast << " Mo/s"
              << (*Sha256::acceleration() ? std::string(" (") + Sha256::acceleration() + ")" : std::string(" (sans acceleration)"))
              << std::endl;

    // Liaison chiffrée de bout en bout (127.0.0.1) : 64 Mo.
    std::string err;
    net::TcpServer srv;
    if (!srv.listen("127.0.0.1", port, err)) return check(false, "ecoute locale " + err);
    auto c = net::TcpStream::connectTo("127.0.0.1", port, err);
    auto s = c ? srv.accept(err, 3000) : nullptr;
    if (!c || !s) return check(false, "connexion locale " + err);
    net::ChannelKeys ck;
    ck.sendKey = randomKey();
    ck.recvKey = randomKey();
    net::ChannelKeys sk;
    sk.sendKey = ck.recvKey;
    sk.recvKey = ck.sendKey;
    c->startEncryption(ck);
    s->startEncryption(sk);
    t0 = Clock::now();
    auto reader = std::async(std::launch::async, [&] {
        std::vector<char> buf(1 << 20);
        size_t got = 0;
        while (got < n) {
            const size_t k = std::min(buf.size(), n - got);
            if (!s->readAll(buf.data(), k)) return false;
            got += k;
        }
        return true;
    });
    bool sent = true;
    for (size_t off = 0; off < n && sent; off += 1 << 20) sent = c->writeAll(data.data() + off, 1 << 20);
    sent = sent && c->flush();
    const bool got = reader.get();
    const int link = mbps(n, Clock::now() - t0);
    std::cout << "  INFO   liaison chiffree locale : " << link << " Mo/s" << std::endl;
    check(sent && got, "64 Mo transmis par la liaison chiffree");
}

template <class F>
auto runJob(pc::Engine& engine, F f) {
    using R = decltype(f(std::declval<pc::JobContext&>()));
    auto promise = std::make_shared<std::promise<R>>();
    auto future = promise->get_future();
    engine.post("test", [promise, f](pc::JobContext& ctx) { promise->set_value(f(ctx)); });
    return future.get();
}

bool waitConnected(pc::Engine& engine, bool wanted) {
    for (int i = 0; i < 100; ++i) {
        if (engine.status().connected == wanted) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

struct Result {
    bool ok = false;
    std::string hash, note, err;
    bool busy = false;
    agent::SaveInfo info;
    proto::Response response;
};

// Faux homebrew .nro : en-tête "NRO0", puis section "ASET" qui contient l'image.
std::string makeNro(const std::string& jpeg) {
    std::string nro(0x80, '\0');
    nro.replace(0x10, 4, "NRO0");
    auto put32 = [](std::string& s, size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) s[at + i] = static_cast<char>((v >> (8 * i)) & 0xFF);
    };
    put32(nro, 0x18, 0x80);  // taille du programme = début des données ajoutées
    std::string asset(0x38, '\0');
    asset.replace(0, 4, "ASET");
    put32(asset, 0x08, 0x38);  // image juste après l'en-tête ASET
    put32(asset, 0x10, static_cast<uint32_t>(jpeg.size()));
    return nro + asset + jpeg;
}


// Valeur d'un littéral C++ qui commence à t[i] (le guillemet) ; i passe après le guillemet fermant.
bool readLiteral(const std::string& t, size_t& i, std::string& out) {
    if (i >= t.size() || t[i] != '"') return false;
    out.clear();
    for (++i; i < t.size(); ++i) {
        const char c = t[i];
        if (c == '"') {
            ++i;
            return true;
        }
        if (c == '\n') return false;
        if (c == '\\' && i + 1 < t.size()) {
            const char n = t[++i];
            out += n == 'n' ? '\n' : n == 't' ? '\t' : n;
            continue;
        }
        out += c;
    }
    return false;
}

void skipSpaces(const std::string& t, size_t& i) {
    while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
}

// Textes à traduire du code : tr("..."), trf("..."), trn("...", "..."), N_("...").
std::map<std::string, std::string> sourceTexts(const fs::path& root) {
    std::map<std::string, std::string> found;  // texte -> premier fichier où il apparaît
    for (const char* dir : {"core", "ui", "remote", "compact", "pc", "pc/gui", "switch/source", "3ds/source"}) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(root / dir, ec)) {
            const fs::path& path = entry.path();
            const std::string name = path.filename().string();
            if ((path.extension() != ".cpp" && path.extension() != ".hpp") || name.rfind("selftest", 0) == 0 ||
                name.rfind("uitest", 0) == 0) {
                continue;
            }
            std::ifstream in(path, std::ios::binary);
            const std::string t((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            for (const std::string fn : {"tr(", "trf(", "trn(", "N_("}) {
                for (size_t pos = t.find(fn); pos != std::string::npos; pos = t.find(fn, pos + 1)) {
                    if (pos > 0 && (std::isalnum(static_cast<unsigned char>(t[pos - 1])) || t[pos - 1] == '_')) continue;
                    size_t i = pos + fn.size();
                    skipSpaces(t, i);
                    std::string text;
                    if (!readLiteral(t, i, text)) continue;
                    found.emplace(text, std::string(dir) + "/" + name);
                    skipSpaces(t, i);
                    if (fn == "trn(" && i < t.size() && t[i] == ',') {
                        ++i;
                        skipSpaces(t, i);
                        if (readLiteral(t, i, text)) found.emplace(text, std::string(dir) + "/" + name);
                    }
                }
            }
        }
    }
    return found;
}

std::set<std::string> placeholders(const std::string& text) {
    std::set<std::string> out;
    for (size_t i = 0; i + 2 < text.size(); ++i) {
        if (text[i] == '{' && std::isdigit(static_cast<unsigned char>(text[i + 1])) && text[i + 2] == '}') {
            out.insert(text.substr(i, 3));
        }
    }
    return out;
}

// Langues : textes, pluriels, dates, et une traduction pour chaque texte du code.
void testI18n() {
    std::cout << "Langues" << std::endl;
    check(std::string(i18n::language()) == "en" && std::string(tr("Settings")) == "Settings",
          "anglais par defaut (premiere installation)");
    check(trn("{0} game", "{0} games", 1) == "1 game" && trn("{0} game", "{0} games", 0) == "0 games",
          "anglais : pluriel (0 au pluriel)");
    check(i18n::date("07/12/2026 14:30") == "2026-12-07 14:30" && humanSize(1536) == "1.5 KB",
          "anglais : date aaaa-mm-jj et taille 1.5 KB");
    i18n::setLanguage("fr");
    check(std::string(i18n::language()) == "fr" && std::string(tr("Settings")) == "Paramètres", "francais : traduit");
    check(trn("{0} game", "{0} games", 0) == "0 jeu" && trn("{0} game", "{0} games", 1) == "1 jeu" &&
              trn("{0} game", "{0} games", 3) == "3 jeux",
          "francais : pluriel (0 et 1 au singulier)");
    check(trf("Remove \"{0}\"?", "Dusk") == "Retirer « Dusk » ?", "francais : valeur inseree a sa place");
    check(i18n::date("07/12/2026 14:30") == "07/12/2026 14:30" && humanSize(1536) == "1,5 Ko",
          "francais : date jj/mm/aaaa et taille 1,5 Ko");
    const char* unknown = "Text with no translation";
    check(i18n::translate(unknown) == unknown, "texte sans traduction : anglais");
    i18n::setLanguage("tlh");
    check(std::string(i18n::language()) == "en" && i18n::normalize("tlh") == "en" && i18n::normalize("fr") == "fr",
          "langue inconnue : anglais");
    i18n::setLanguage("en");

    model::Settings s;
    check(s.language == "en", "reglage par defaut : anglais");
    s.language = "fr";
    model::Settings back;
    proto::Row row = model::toRow(s);
    check(model::fromRow(row, back) && back.language == "fr", "langue transmise entre le PC et la Switch");
    row.resize(5);  // version precedente, sans la langue
    model::Settings old;
    check(model::fromRow(row, old) && old.language == "en", "reglages d'une version precedente : anglais");

#ifdef SB_SOURCE_DIR
    const auto texts = sourceTexts(pc::pathFromUtf8(SB_SOURCE_DIR));
    check(texts.size() > 400, "textes du code releves (" + std::to_string(texts.size()) + ")");
    // MISTYFILE_SELFTEST_ALL=1 : liste complete (sinon les 8 premiers).
    const int shown = _wgetenv(L"MISTYFILE_SELFTEST_ALL") ? 100000 : 8;
    for (size_t l = 0; l < i18n::languageCount(); ++l) {
        const std::string code = i18n::languageAt(l).code;
        if (code == "en") continue;
        std::string missing, unused, badArgs;
        int nMissing = 0, nUnused = 0, nBad = 0;
        i18n::setLanguage(code);
        for (const auto& [text, file] : texts) {
            if (!i18n::hasTranslation(code, text)) {
                if (nMissing++ < shown) missing += "\n           " + file + " : " + text;
            } else if (placeholders(text) != placeholders(i18n::translate(text.c_str()))) {
                if (nBad++ < shown) badArgs += "\n           " + text;
            }
        }
        for (const auto& key : i18n::keys(code)) {
            if (!texts.count(std::string(key)) && nUnused++ < shown) unused += "\n           " + std::string(key);
        }
        i18n::setLanguage("en");
        check(nMissing == 0, code + " : chaque texte du code est traduit" + (nMissing ? " (" + std::to_string(nMissing) + " manquants)" : std::string()) + missing);
        check(nBad == 0, code + " : memes {0}, {1}... dans les traductions" + badArgs);
        check(nUnused == 0, code + " : aucune traduction inutilisee" + unused);
    }
#endif
}


// ---------------------------------------------------------------- QR code et images PNG

// Multiplication GF(256) par tables (autre méthode que celle de core/qr) pour relire les codes.
uint8_t gfMulTable(uint8_t a, uint8_t b) {
    static uint8_t expTable[512];
    static uint8_t logTable[256];
    static bool ready = false;
    if (!ready) {
        int x = 1;
        for (int i = 0; i < 255; ++i) {
            expTable[i] = static_cast<uint8_t>(x);
            logTable[x] = static_cast<uint8_t>(i);
            x <<= 1;
            if (x & 0x100) x ^= 0x11D;
        }
        for (int i = 255; i < 512; ++i) expTable[i] = expTable[i - 255];
        ready = true;
    }
    if (a == 0 || b == 0) return 0;
    return expTable[logTable[a] + logTable[b]];
}

// Relit un QR code comme un lecteur : repères, format (deux copies), démasquage, zigzag,
// blocs, correction (syndromes nuls), puis le texte. "" : illisible.
std::string readQr(const qr::Code& code, uint32_t* versionBits = nullptr) {
    const int n = code.size;
    if (n < 21 || (n - 17) % 4 != 0 || code.modules.size() != static_cast<size_t>(n) * n) return "";
    const int ver = (n - 17) / 4;
    auto dark = [&](int x, int y) { return code.dark(x, y); };
    auto finder = [&](int x0, int y0) {
        for (int dy = 0; dy < 7; ++dy) {
            for (int dx = 0; dx < 7; ++dx) {
                const int d = std::max(std::abs(dx - 3), std::abs(dy - 3));
                if (dark(x0 + dx, y0 + dy) != (d != 2)) return false;
            }
        }
        return true;
    };
    if (!finder(0, 0) || !finder(n - 7, 0) || !finder(0, n - 7) || !dark(8, n - 8)) return "";
    uint32_t f1 = 0, f2 = 0;
    for (int i = 0; i <= 5; ++i) f1 |= uint32_t(dark(8, i)) << i;
    f1 |= uint32_t(dark(8, 7)) << 6 | uint32_t(dark(8, 8)) << 7 | uint32_t(dark(7, 8)) << 8;
    for (int i = 9; i < 15; ++i) f1 |= uint32_t(dark(14 - i, 8)) << i;
    for (int i = 0; i < 8; ++i) f2 |= uint32_t(dark(n - 1 - i, 8)) << i;
    for (int i = 8; i < 15; ++i) f2 |= uint32_t(dark(8, n - 15 + i)) << i;
    if (f1 != f2) return "";
    int mask = -1;
    for (int m = 0; m < 8; ++m) {
        if (qr::formatBits(0, m) == f1) mask = m;  // niveau M
    }
    if (mask < 0) return "";
    if (versionBits && ver >= 7) {
        *versionBits = 0;
        for (int i = 0; i < 18; ++i) *versionBits |= uint32_t(dark(n - 11 + i % 3, i / 3)) << i;
    }

    // Modules fixes, décrits zone par zone (table des repères d'alignement de la norme).
    static const std::vector<std::vector<int>> kAlign = {{},           {},           {6, 18},      {6, 22},
                                                         {6, 26},      {6, 30},      {6, 34},      {6, 22, 38},
                                                         {6, 24, 42},  {6, 26, 46},  {6, 28, 50}};
    std::vector<uint8_t> fixed(static_cast<size_t>(n) * n, 0);
    auto mark = [&](int x0, int y0, int x1, int y1) {
        for (int y = std::max(0, y0); y <= std::min(n - 1, y1); ++y) {
            for (int x = std::max(0, x0); x <= std::min(n - 1, x1); ++x) fixed[static_cast<size_t>(y) * n + x] = 1;
        }
    };
    mark(0, 0, 8, 8);
    mark(n - 8, 0, n - 1, 8);
    mark(0, n - 8, 8, n - 1);
    mark(6, 0, 6, n - 1);
    mark(0, 6, n - 1, 6);
    const auto& centers = kAlign[static_cast<size_t>(ver)];
    for (int cy : centers) {
        for (int cx : centers) {
            const bool corner = (cx == 6 && cy == 6) || (cx == 6 && cy == centers.back()) || (cx == centers.back() && cy == 6);
            if (!corner) mark(cx - 2, cy - 2, cx + 2, cy + 2);
        }
    }
    if (ver >= 7) {
        mark(n - 11, 0, n - 9, 5);
        mark(0, n - 11, 5, n - 9);
    }

    auto masked = [mask](int x, int y) {
        switch (mask) {
            case 0: return (x + y) % 2 == 0;
            case 1: return y % 2 == 0;
            case 2: return x % 3 == 0;
            case 3: return (x + y) % 3 == 0;
            case 4: return (x / 3 + y / 2) % 2 == 0;
            case 5: return x * y % 2 + x * y % 3 == 0;
            case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
            default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
        }
    };
    std::vector<uint8_t> raw;
    uint8_t acc = 0;
    int nbits = 0;
    bool up = true;
    for (int x = n - 1; x >= 1; x -= 2) {
        if (x == 6) x = 5;
        for (int k = 0; k < n; ++k) {
            const int y = up ? n - 1 - k : k;
            for (int col = x; col >= x - 1; --col) {
                if (fixed[static_cast<size_t>(y) * n + col]) continue;
                acc = static_cast<uint8_t>(acc << 1 | (dark(col, y) != masked(col, y)));
                if (++nbits == 8) {
                    raw.push_back(acc);
                    acc = 0;
                    nbits = 0;
                }
            }
        }
        up = !up;
    }
    const size_t total = static_cast<size_t>(qr::rawCodewords(ver));
    if (raw.size() < total) return "";
    raw.resize(total);

    // Blocs : d'abord les données mélangées, puis les corrections.
    const int blocks = qr::blockCount(ver), ec = qr::eccPerBlock(ver);
    const int shortBlocks = blocks - static_cast<int>(total) % blocks;
    const int shortData = static_cast<int>(total) / blocks - ec;
    std::vector<std::vector<uint8_t>> parts(static_cast<size_t>(blocks));
    size_t at = 0;
    for (int i = 0; i <= shortData; ++i) {
        for (int b = 0; b < blocks; ++b) {
            if (i == shortData && b < shortBlocks) continue;
            parts[static_cast<size_t>(b)].push_back(raw[at++]);
        }
    }
    for (int i = 0; i < ec; ++i) {
        for (int b = 0; b < blocks; ++b) parts[static_cast<size_t>(b)].push_back(raw[at++]);
    }
    std::vector<uint8_t> data;
    for (int b = 0; b < blocks; ++b) {
        const auto& part = parts[static_cast<size_t>(b)];
        uint8_t alpha = 1;
        for (int i = 0; i < ec; ++i) {  // c(alpha^i) doit valoir 0
            uint8_t s = 0;
            for (uint8_t c : part) s = static_cast<uint8_t>(gfMulTable(s, alpha) ^ c);
            if (s != 0) return "";
            alpha = gfMulTable(alpha, 2);
        }
        data.insert(data.end(), part.begin(), part.end() - ec);
    }
    // Mode « octets » (0100), longueur, texte.
    size_t bit = 0;
    auto take = [&](int count) {
        uint32_t v = 0;
        for (int i = 0; i < count; ++i, ++bit) {
            if (bit / 8 >= data.size()) return uint32_t(0xFFFFFFFF);
            v = v << 1 | ((data[bit / 8] >> (7 - bit % 8)) & 1);
        }
        return v;
    };
    if (take(4) != 4) return "";
    const uint32_t len = take(ver < 10 ? 8 : 16);
    std::string text;
    for (uint32_t i = 0; i < len; ++i) {
        const uint32_t c = take(8);
        if (c > 255) return "";
        text += static_cast<char>(c);
    }
    return text;
}

void testQr() {
    std::cout << "QR code" << std::endl;
    const std::vector<uint8_t> hello = {32, 91, 11, 120, 209, 114, 220, 77, 67, 64, 236, 17, 236};
    const std::vector<uint8_t> helloEc = {168, 72, 22, 82, 217, 54, 156, 0, 46, 15, 180, 122, 16};
    check(qr::reedSolomon(hello, 13) == helloEc, "QR : correction Reed-Solomon (exemple HELLO WORLD 1-Q)");
    check(qr::formatBits(1, 0) == 0x77C4 && qr::formatBits(0, 0) == 0x5412 && qr::formatBits(3, 0) == 0x355F &&
              qr::formatBits(2, 0) == 0x1689,
          "QR : bits de format (table de la norme)");
    const int expected[] = {16, 28, 44, 64, 86, 108, 124, 154, 182, 216};
    bool capacity = true;
    for (int v = 1; v <= 10; ++v) capacity = capacity && qr::dataCodewords(v) == expected[v - 1];
    check(capacity, "QR : capacite des versions 1 a 10 en correction M (table de la norme)");

    const std::string url = "https://www.google.com/device";
    qr::Code code;
    const bool urlOk = qr::encode(url, code) && code.size == 29 && readQr(code) == url;
    check(urlOk, "QR : adresse de Google (version 3), relue telle quelle (" + std::to_string(code.size) + " modules)");
    std::string longText;
    for (int i = 0; i < 150; ++i) longText += static_cast<char>('a' + i % 26);
    uint32_t versionBits = 0;
    check(qr::encode(longText, code) && code.size == 49 && readQr(code, &versionBits) == longText,
          "QR : 150 caracteres (version 8, 4 blocs), relus tels quels");
    check(versionBits == 0x085BC, "QR : information de version 8 (table de la norme)");
    const std::string most(213, 'x');
    check(qr::encode(most, code) && code.size == 57 && readQr(code) == most, "QR : 213 octets (version 10, la plus grande)");
    check(!qr::encode(most + "x", code) && !qr::encode("", code), "QR : texte vide ou trop long refuse");
    bool all = true;
    for (size_t len = 1; len <= 120 && all; len += 7) {
        std::string t;
        for (size_t i = 0; i < len; ++i) t += static_cast<char>(32 + (i * 37 + len) % 95);
        all = qr::encode(t, code) && readQr(code) == t;
    }
    check(all, "QR : textes de 1 a 120 caracteres, tous relus");
}

// Noms et images des jeux 3DS (SMDH) et DS (bannière de la ROM), avec des fichiers inventés.
void testDsMedia() {
    std::cout << "Jeux 3DS et DS : noms et images" << std::endl;
    std::vector<uint8_t> smdh(dsmedia::kSmdhSize, 0);
    std::memcpy(smdh.data(), "SMDH", 4);
    const auto title = [&smdh](size_t lang, size_t at, const std::string& text) {
        const std::u16string wide = dsmedia::utf8ToUtf16(text);
        for (size_t i = 0; i < wide.size(); ++i) {
            smdh[8 + lang * 0x200 + at + i * 2] = static_cast<uint8_t>(wide[i] & 255);
            smdh[8 + lang * 0x200 + at + i * 2 + 1] = static_cast<uint8_t>(wide[i] >> 8);
        }
    };
    check(dsmedia::smdhName(smdh.data(), smdh.size(), 2).empty(), "SMDH sans nom : vide");
    title(0, 0, "\xE3\x83\x9D\xE3\x82\xB1");
    check(dsmedia::smdhName(smdh.data(), smdh.size(), 2) == "\xE3\x83\x9D\xE3\x82\xB1", "SMDH : japonais s'il n'y a rien d'autre");
    title(1, 0, "Super\nGame  3D ");
    check(dsmedia::smdhName(smdh.data(), smdh.size(), 2) == "Super Game 3D", "SMDH : anglais a defaut, sur une ligne");
    title(2, 0x80, "Épopée");
    check(dsmedia::smdhName(smdh.data(), smdh.size(), 2) == "Épopée" && dsmedia::smdhName(smdh.data(), smdh.size(), 99) == "Super Game 3D",
          "SMDH : langue de la console, nom long si le court manque");
    check(dsmedia::smdhName(smdh.data(), smdh.size() - 1, 1).empty(), "SMDH tronque : refuse");
    // Pixel (9, 2) rouge, pixel (47, 47) bleu : tuiles de 8 x 8, rangs entrelacés.
    const auto pixel = [&smdh](size_t index, uint16_t color) {
        smdh[0x24C0 + index * 2] = static_cast<uint8_t>(color & 255);
        smdh[0x24C0 + index * 2 + 1] = static_cast<uint8_t>(color >> 8);
    };
    pixel(64 + 9, 0xF800);  // tuile 1, x = 1, y = 2
    pixel(35 * 64 + 63, 0x001F);
    std::vector<uint16_t> tiled;
    check(dsmedia::smdhIcon(smdh.data(), smdh.size(), tiled), "SMDH : image lue");
    const std::vector<uint8_t> icon = dsmedia::iconToRgba(tiled, dsmedia::kSmdhIcon);
    const auto at = [&icon](size_t x, size_t y) { return &icon[(y * 48 + x) * 4]; };
    check(icon.size() == 48 * 48 * 4 && at(9, 2)[0] == 255 && at(9, 2)[2] == 0 && at(47, 47)[2] == 255 && at(0, 0)[0] == 0 && at(0, 0)[3] == 255,
          "SMDH : pixels a leur place");
    check(dsmedia::iconToRgba(tiled, 40).empty(), "image de mauvaise taille refusee");

    std::string rom(0x2000, '\0');
    const size_t banner = 0x1000;
    rom[0x69] = 0x10;  // position de la bannière
    rom[banner] = 1;
    rom[banner + 0x220 + 5 * 2] = 0x1F;                      // couleur 5 : rouge
    rom[banner + 0x20 + 32 * 5 + 3 * 4 + 1] = 0x50;          // tuile 5 (x 8..15, y 8..15), y = 3, x = 3
    const auto readAt = [&rom](uint64_t offset, size_t n, void* out) {
        if (offset + n > rom.size()) return false;
        std::memcpy(out, rom.data() + offset, n);
        return true;
    };
    std::vector<uint8_t> nds;
    const bool read = dsmedia::ndsIcon(readAt, rom.size(), nds);
    const auto ndsAt = [&nds](size_t x, size_t y) { return &nds[(y * 64 + x) * 4]; };
    check(read && nds.size() == 64 * 64 * 4 && ndsAt(22, 22)[0] == 255 && ndsAt(23, 23)[3] == 255 && ndsAt(24, 22)[3] == 0 && ndsAt(0, 0)[3] == 0,
          "ROM DS : image de la banniere, fond transparent");
    rom[0x6B] = 0x7F;
    check(!dsmedia::ndsIcon(readAt, rom.size(), nds), "ROM DS : banniere hors du fichier refusee");
    const auto paths = dsmedia::ndsRomPaths("sdmc:/roms/nds/saves/Jeu (Europe).sav");
    check(paths.size() == 6 && paths[0] == "sdmc:/roms/nds/Jeu (Europe).nds" && paths[3] == "sdmc:/roms/nds/saves/Jeu (Europe).nds" &&
              dsmedia::ndsRomPaths("sdmc:/a.sav").size() == 3 && dsmedia::ndsRomPaths("sdmc:/a").empty(),
          "ROM DS cherchee a cote de la save et dans le dossier parent");
    const std::string mixed = "Pok\xC3\xA9mon \xF0\x9F\x8E\xAE \xE2\x98\x85";
    const std::u16string wide = dsmedia::utf8ToUtf16(mixed);
    const std::vector<uint16_t> units(wide.begin(), wide.end());
    check(dsmedia::utf16ToUtf8(units.data(), units.size()) == mixed && dsmedia::utf8ToUtf16("\xC3").size() == 1,
          "noms de fichiers : UTF-8 et UTF-16 dans les deux sens");
}

void testPng() {
    std::cout << "Images PNG" << std::endl;
    const int w = 64, h = 40;
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &rgba[(static_cast<size_t>(y) * w + x) * 4];
            p[0] = static_cast<uint8_t>(x * 4);
            p[1] = static_cast<uint8_t>(y * 6);
            p[2] = static_cast<uint8_t>((x * y) & 0xFF);
            p[3] = static_cast<uint8_t>(x < 8 ? 0 : 255 - y);
        }
    }
    std::string file;
    int rw = 0, rh = 0;
    std::vector<uint8_t> back;
    const bool encoded = png::encode(w, h, rgba.data(), file) && file.size() < rgba.size();
    check(encoded, "PNG : image compressee (" + std::to_string(file.size()) + " octets au lieu de " + std::to_string(rgba.size()) + ")");
    check(png::decode(file, 256, rw, rh, back) && rw == w && rh == h && back == rgba, "PNG : relue a l'identique");
    check(!png::decode(file, 32, rw, rh, back), "PNG : image plus grande que permis refusee");
    std::string broken = file;
    broken[broken.size() / 2] = static_cast<char>(broken[broken.size() / 2] ^ 0x5A);
    check(!png::decode(broken, 256, rw, rh, back), "PNG : fichier abime refuse");
    check(!png::decode(file.substr(0, file.size() - 20), 256, rw, rh, back) && !png::decode("", 256, rw, rh, back) &&
              !png::decode(std::string(500, 'x'), 256, rw, rh, back),
          "PNG : fichier coupe, vide ou quelconque refuse");
    std::vector<uint8_t> big(256u * 256u * 4u, 200);
    int bw = 256, bh = 256;
    png::shrink(bw, bh, big, 128);
    check(bw == 128 && bh == 128 && big.size() == 128u * 128u * 4u && big[0] == 200, "PNG : image reduite de 256 a 128");
}

}  // namespace

// Partie 3DS de l'app PC, en mode local : une fausse 3DS avec un jeu 3DS et des jeux DS, pendant que
// la partie Switch tourne aussi.
void testN3ds(const fs::path& work) {
    std::cout << "3DS et DS (mode local)" << std::endl;
    std::string err;
    using Kind = agent::Location::Kind;
    agent::Location loc;
    check(agent::Location::fromArgs({"3ds", "0004000000ABCD00"}, loc, err) && loc.kind == Kind::Ctr &&
              loc.console() == Console::N3ds && !loc.singleFile() &&
              agent::Location::fromArgs({"nds", "sdmc:/roms//nds/saves/Jeu.sav"}, loc, err) && loc.kind == Kind::Nds &&
              loc.path == "sdmc:/roms/nds/saves/Jeu.sav" && loc.singleFile(),
          "emplacements 3DS (jeu) et DS (fichier .sav) reconnus");
    check(!agent::Location::fromArgs({"3ds", "zz"}, loc, err) && !agent::Location::fromArgs({"nds", "sdmc:/roms/jeu.nds"}, loc, err) &&
              !agent::Location::fromArgs({"nds", "sdmc:/../x.sav"}, loc, err) && !agent::Location::fromArgs({"nds", "sdmc:/roms/.sav"}, loc, err),
          "emplacements 3DS et DS douteux refuses");
    {
        agent::Location card, digital;
        check(agent::Location::fromArgs({"3ds", "0004000000ABCD00", "card"}, card, err) &&
                  agent::Location::fromArgs({"3ds", "0004000000ABCD00"}, digital, err) && card.card && !digital.card &&
                  card.key() != digital.key() && card.label() != digital.label() && card.toArgs().size() == 3 &&
                  digital.toArgs().size() == 2 && !agent::Location::fromArgs({"3ds", "0004000000ABCD00", "sd"}, loc, err),
              "cartouche et jeu installe : deux emplacements");
        model::NewGame a, b;
        model::setLocation(a, card);
        a.name = "Aventure 3DS";
        check(model::fromArgs(model::toArgs(a), b) && b.card && b.titleId == card.titleId && b.platform == Platform::Ctr,
              "ajout d'une cartouche transmis au PC");
        model::GameInfo c, d, e;
        c.id = "a1";
        model::setLocation(c, card);
        d = c;
        d.card = false;
        const bool sent = model::fromRow(model::toRow(c), e) && e.card;
        check(sent && model::fromRow(model::toRow(d), e) && !e.card && model::toRow(d).size() == 32,
              "jeu en cartouche transmis a la console ; ligne des autres jeux inchangee");
    }
    check(agent::isNdsSaveName("A.SAV") && agent::isNdsSaveName("a.sav1") && !agent::isNdsSaveName("a.sav0") &&
              !agent::isNdsSaveName("a.nds") && !agent::isNdsSaveName(".sav"),
          "noms de fichiers de save DS");
    err.clear();
    {
        const std::string before = tr("Receive from Switch");
        std::string inside, after;
        {
            const i18n::ConsoleScope scope("3DS");
            inside = tr("Receive from Switch");
        }
        after = tr("Receive from Switch");
        check(before.find("Switch") != std::string::npos && inside == "Receive from 3DS" && after == before,
              "textes : « Switch » devient « 3DS » dans la partie 3DS, et la seulement");
    }

    // --- La fausse 3DS
    const fs::path root = work / "3ds";
    const std::string tid = "0004000000ABCD00";
    const fs::path ctrSave = root / "3ds" / tid / "save";
    writeFile(root / "3ds" / tid / "name.txt", "Aventure 3DS");
    writeFile(ctrSave / "main", randomData(90000, 70));
    writeFile(ctrSave / "extra" / "photo.bin", randomData(3000, 71));
    const fs::path sdSaves = root / "sd" / "roms" / "nds" / "saves";
    writeFile(sdSaves / "Aventure DS.sav", randomData(65536, 72));
    writeFile(sdSaves / "Voisin.sav", randomData(8192, 73));
    const std::string sdNeighbour = dirHash(sdSaves);
    pc::FakeBackend backend(root, Console::N3ds);

    // --- Deux contrôleurs en même temps, chacun ses ports et ses données
    pc::Controller sw, ds;
    pc::ControllerOptions so;
    so.localOnly = true;
    so.ports = proto::Ports::fromBase(47945);
    so.dataDir = work / "n3ds-data";
    check(sw.start(so, err), "partie Switch demarree " + err);
    pc::ControllerOptions dsOptions = so;
    dsOptions.console = Console::N3ds;
    dsOptions.ports = proto::Ports::fromBase(47950);
    dsOptions.dataDir = so.dataDir / "3ds";
    dsOptions.setLanguage = false;
    check(ds.start(dsOptions, err), "partie 3DS demarree en meme temps " + err);
    check(proto::Ports::forConsole(Console::Switch).tcp == proto::Ports().tcp &&
              proto::Ports::forConsole(Console::N3ds).tcp != proto::Ports().tcp,
          "ports de la 3DS a part ; ceux de la Switch n'ont pas change");

    const secure::Identity me{secure::newId(), "3DS de test"};
    const crypto::Key key = randomKey();
    const std::string pcId = ds.identity().id;
    if (auto request = ds.requestPairing(me.id, me.name, "127.0.0.1")) ds.finishPairing(request, true, key, "");
    check(ds.pairedSwitches().size() == 1 && sw.pairedSwitches().empty() && sw.identity().id != pcId,
          "association de la 3DS : inconnue de la partie Switch");
    FakeSwitch fake(backend, dsOptions.ports, me, keyOf(pcId, key));
    fake.start();
    auto wait = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 1500; ++i) {
            sw.tick();
            ds.tick();
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    auto settle = [&] {
        int calm = 0;
        return wait([&] {
            bool pending = ds.working();
            for (const auto& g : ds.games()) pending = pending || g.pending > 0;
            calm = pending ? 0 : calm + 1;
            return calm >= 5;
        });
    };
    auto game = [&](const std::string& id) {
        for (const auto& g : ds.games()) {
            if (g.id == id) return g;
        }
        return model::GameInfo();
    };
    check(wait([&] { return ds.online(); }) && !sw.online(), "la 3DS se connecte a la partie 3DS, pas a la partie Switch");

    ui::Rows profiles, titles;
    bool listed = false;
    ds.listProfiles([&](bool ok, const std::string&, const ui::Rows& rows) {
        if (ok) profiles = rows;
        listed = true;
    });
    wait([&] { return listed; });
    listed = false;
    if (!profiles.empty()) {
        ds.listTitles(profiles[0][0], [&](bool ok, const std::string&, const ui::Rows& rows) {
            if (ok) titles = rows;
            listed = true;
        });
        wait([&] { return listed; });
    }
    check(titles.size() == 1 && titles[0][0] == tid && titles[0][1] == "Aventure 3DS", "liste des jeux 3DS");

    // --- Jeu 3DS : un dossier, comme celui d'un émulateur
    model::NewGame ng;
    ng.platform = Platform::Ctr;
    ng.titleId = tid;
    ng.titleName = "Aventure 3DS";
    const fs::path ctrPc = work / "n3ds-pc" / "aventure";
    ng.pcDir = pc::pathToUtf8(ctrPc);
    const bool wrongConsole = sw.addGame(ng, err).empty() && err.find("another console") != std::string::npos;
    check(wrongConsole, "jeu 3DS refuse par la partie Switch (" + err + ")");
    err.clear();
    const std::string ctr = ds.addGame(ng, err);
    settle();
    check(!ctr.empty() && game(ctr).name == "Aventure 3DS" && game(ctr).platform == Platform::Ctr &&
              game(ctr).verdict == pc::Verdict::OnlySwitch,
          "jeu 3DS ajoute : seulement sur la 3DS " + err);
    ds.sync(ctr, model::SyncMode::Smart);
    settle();
    check(game(ctr).verdict == pc::Verdict::UpToDate && dirHash(ctrPc) == dirHash(ctrSave), "save 3DS recue sur le PC " + game(ctr).lastMessage);
    writeFile(ctrPc / "main", randomData(90000, 74));
    ds.check(ctr);
    settle();
    ds.sync(ctr, model::SyncMode::Smart);
    settle();
    check(game(ctr).verdict == pc::Verdict::UpToDate && dirHash(ctrPc) == dirHash(ctrSave) &&
              countSubdirs(root / "backups" / ("3ds_" + tid)) == 1,
          "save 3DS renvoyee du PC, copie de securite sur la 3DS");

    // --- Jeu DS : un seul fichier, au milieu des saves des autres jeux
    const fs::path dsDir = work / "n3ds-pc" / "ds";
    const fs::path dsPc = dsDir / "Mon aventure.sav";  // nom différent sur le PC : sans importance
    writeFile(dsDir / "Autre jeu.sav", "save d'un autre jeu");
    writeFile(dsDir / "melonDS.exe", "un programme a cote");
    model::NewGame nds;
    nds.platform = Platform::Nds;
    nds.name = "Aventure DS";
    nds.sdPath = "sdmc:/roms/nds/saves/Aventure DS.sav";
    nds.pcDir = pc::pathToUtf8(dsDir);
    const bool folderRefused = ds.addGame(nds, err).empty() && err.find(".sav") != std::string::npos;
    check(folderRefused, "jeu DS : un dossier du PC est refuse (" + err + ")");
    err.clear();
    nds.pcDir = pc::pathToUtf8(dsPc);
    const std::string dsGame = ds.addGame(nds, err);
    settle();
    check(!dsGame.empty() && game(dsGame).verdict == pc::Verdict::OnlySwitch && game(dsGame).swFiles == 1,
          "jeu DS ajoute : seulement sur la 3DS " + err);
    ds.sync(dsGame, model::SyncMode::Smart);
    settle();
    auto text = [](const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const auto filesIn = [](const fs::path& dir) {
        size_t n = 0;
        std::error_code ec;
        for (const auto& item : fs::directory_iterator(dir, ec)) n += item.exists() ? 1 : 0;
        return n;
    };
    check(game(dsGame).verdict == pc::Verdict::UpToDate && text(dsPc) == randomData(65536, 72) &&
              text(dsDir / "Autre jeu.sav") == "save d'un autre jeu" && filesIn(dsDir) == 3,
          "save DS recue : son fichier seulement, les voisins ne bougent pas " + game(dsGame).lastMessage);
    writeFile(sdSaves / "Aventure DS.sav", randomData(65536, 75));
    ds.check(dsGame);
    settle();
    check(game(dsGame).verdict == pc::Verdict::SwitchNewer, "save DS changee sur la 3DS : vue");
    ds.sync(dsGame, model::SyncMode::Smart);
    settle();
    std::error_code ec;
    bool kept = false;
    for (const auto& item : fs::recursive_directory_iterator(ds.backupDirFor(dsGame), ec)) {
        kept = kept || (item.path().filename() == "Mon aventure.sav" && text(item.path()) == randomData(65536, 72));
    }
    check(text(dsPc) == randomData(65536, 75) && kept && filesIn(dsDir) == 3,
          "nouvelle save DS recue, l'ancienne gardee en copie de securite sous son nom");
    writeFile(dsPc, randomData(65536, 72));
    ds.check(dsGame);
    settle();
    ds.sync(dsGame, model::SyncMode::Smart);
    settle();
    check(game(dsGame).verdict == pc::Verdict::UpToDate && dirHash(sdSaves) == sdNeighbour,
          "save DS renvoyee du PC : meme nom sur la 3DS, saves voisines intactes");

    // --- Refus : emplacement d'une autre console, save DS qui n'en est pas une
    {
        std::vector<Entry> tree(1);
        tree[0].path = agent::kSingleFile;
        tree[0].size = 10;
        const bool good = agent::checkSingleFileTree(tree, err);
        tree[0].path = "autre.sav";
        const bool badName = !agent::checkSingleFileTree(tree, err);
        tree[0].path = agent::kSingleFile;
        tree[0].size = agent::kMaxSingleFile + 1;
        const bool tooBig = !agent::checkSingleFileTree(tree, err);
        tree[0].size = 10;
        tree.push_back(tree[0]);
        tree[1].path = "deux.sav";
        check(good && badName && tooBig && !agent::checkSingleFileTree(tree, err) && !agent::checkSingleFileTree({}, err),
              "save DS recue : un fichier, au bon nom, pas trop gros");
    }
    {
        pc::PcPlace place;
        err.clear();
        const fs::path sdmc = work / "azahar" / "sdmc" / "Nintendo 3DS";
        const std::string zeros(32, '0');
        const fs::path titleDir = sdmc / zeros / zeros / "title" / "00040000" / "00abcd00";
        fs::create_directories(titleDir / "data" / "00000001");
        agent::Location ctrLoc;
        ctrLoc.kind = Kind::Ctr;
        ctrLoc.titleId = tid;
        check(pc::checkPcPlace(pc::pathToUtf8(titleDir / "data" / "00000001"), ctrLoc, place, err),
              "dossier de save d'un emulateur 3DS accepte " + err);
        bool tooHigh = true;
        for (const fs::path& dir : {titleDir, titleDir.parent_path(), sdmc, sdmc.parent_path(), sdmc.parent_path().parent_path()}) {
            err.clear();
            tooHigh = tooHigh && !pc::checkPcPlace(pc::pathToUtf8(dir), ctrLoc, place, err) &&
                      err.find("3DS emulator") != std::string::npos;
        }
        check(tooHigh, "dossiers plus hauts de l'emulateur refuses : ils contiennent les jeux (" + err + ")");
#ifdef _WIN32
        agent::Location ndsLoc;
        ndsLoc.kind = Kind::Nds;
        ndsLoc.path = "sdmc:/a.sav";
        check(!pc::checkPcPlace(pc::pathToUtf8(fs::path(_wgetenv(L"SystemRoot")) / "a.sav"), ndsLoc, place, err) &&
                  !pc::checkPcPlace(pc::pathToUtf8(work / "a.exe"), ndsLoc, place, err),
              "save DS : dossier du systeme et autre type de fichier refuses");
#endif
    }
    // --- Le même jeu en cartouche : son propre emplacement, et le droit au même dossier du PC
    {
        const fs::path cardDir = root / "card" / tid;
        writeFile(cardDir / "name.txt", "Aventure 3DS");
        writeFile(cardDir / "save" / "main", randomData(30000, 80));
        const std::string digitalBefore = dirHash(ctrSave);
        titles.clear();
        listed = false;
        ds.listTitles(profiles.empty() ? "" : profiles[0][0], [&](bool ok, const std::string&, const ui::Rows& rows) {
            if (ok) titles = rows;
            listed = true;
        });
        wait([&] { return listed; });
        check(titles.size() == 2 && titles[0].size() == 3 && titles[0][0] == tid && titles[0][2] == "card" && titles[1].size() == 2 &&
                  titles[1][0] == tid,
              "liste des jeux 3DS : la cartouche en premier, puis le meme jeu installe");
        ng.card = true;
        ng.pcDir = pc::pathToUtf8(work / "n3ds-pc" / "cartouche");
        const std::string cart = ds.addGame(ng, err);
        settle();
        check(!cart.empty() && game(cart).card && !game(ctr).card && game(cart).verdict == pc::Verdict::OnlySwitch, "cartouche ajoutee " + err);
        ds.sync(cart, model::SyncMode::Smart);
        settle();
        check(game(cart).verdict == pc::Verdict::UpToDate && dirHash(work / "n3ds-pc" / "cartouche") == dirHash(cardDir / "save") &&
                  dirHash(ctrSave) == digitalBefore,
              "save de la cartouche recue, celle du jeu installe intacte");
        // Le dossier du PC de la cartouche est donné au jeu installé : sa save passe de l'une à l'autre.
        check(ds.updateGame(ctr, "pc", {ng.pcDir}, err), "meme dossier du PC pour les deux versions " + err);
        settle();
        ds.sync(ctr, model::SyncMode::Push);
        settle();
        check(game(ctr).verdict == pc::Verdict::UpToDate && dirHash(ctrSave) == dirHash(cardDir / "save") && dirHash(ctrSave) != digitalBefore,
              "save de la cartouche passee au jeu installe par le PC " + game(ctr).lastMessage);
        check(ds.updateGame(ctr, "pc", {pc::pathToUtf8(ctrPc)}, err), "dossier d'origine remis " + err);
        settle();
        ds.sync(ctr, model::SyncMode::Push);
        settle();
        check(dirHash(ctrSave) == digitalBefore && dirHash(cardDir / "save") == dirHash(work / "n3ds-pc" / "cartouche"),
              "save du jeu installe remise, la cartouche n'a pas bouge");
        // Cartouche retirée
        const std::string cardBefore = dirHash(cardDir / "save");
        writeFile(cardDir / "absent", "");
        writeFile(work / "n3ds-pc" / "cartouche" / "main", randomData(30000, 81));
        ds.check(cart);
        settle();
        check(game(cart).verdict == pc::Verdict::Busy, "cartouche retiree : le jeu reste, en attente");
        ds.sync(cart, model::SyncMode::Push);
        settle();
        check(!game(cart).lastOk && game(cart).lastMessage.find("cartridge") != std::string::npos && dirHash(cardDir / "save") == cardBefore &&
                  dirHash(ctrSave) == digitalBefore,
              "envoi refuse sans la cartouche (" + game(cart).lastMessage + ")");
        ds.removeGame(cart);
        settle();
        check(ds.games().size() == 2 && dirHash(cardDir / "save") == cardBefore, "jeu en cartouche retire de la liste, sa save reste");
        ng.card = false;
    }
    writeFile(root / "3ds" / tid / "busy", "");
    writeFile(ctrPc / "main", randomData(90000, 76));
    ds.check(ctr);
    settle();
    ds.sync(ctr, model::SyncMode::Push);
    settle();
    check(!game(ctr).lastOk && dirHash(ctrPc) != dirHash(ctrSave), "jeu 3DS ouvert : envoi refuse");

    // --- Relecture de la liste 3DS
    fake.stop();
    ds.stop();
    sw.stop();
    err.clear();
    pc::Config saved;
    check(saved.load(dsOptions.dataDir / "config.ini", err) && saved.games.size() == 2 && saved.games[0].loc.kind == Kind::Ctr &&
              saved.games[0].loc.titleId == tid && saved.games[1].loc.kind == Kind::Nds && saved.games[1].loc.path == nds.sdPath,
          "jeux 3DS et DS enregistres puis relus " + err);
    pc::Config swSaved;
    check(swSaved.load(so.dataDir / "config.ini", err) && swSaved.games.empty(), "liste de la Switch a part : vide");
}

int main(int argc, char** argv) {
    pc::setupConsole();
    const auto args = pc::utf8Args(argc, argv);
    if (args.size() < 2) {
        std::cout << "Usage : mistyfile-selftest <dossier de travail vide>" << std::endl;
        return 2;
    }
    const fs::path work = pc::normalizeDir(pc::pathFromUtf8(args[1]));
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work);

    std::string err;
    net::init(err);

    // --- Mise en place : une "Switch" et un "PC" dans des dossiers.
    const fs::path swRoot = work / "switch";
    const fs::path dusk = swRoot / "sd" / "switch" / "dusklight" / "saves";
    writeFile(dusk / "slot0.sav", randomData(150000, 1));
    writeFile(dusk / "config" / "options.ini", "volume=7\n");
    const std::string titleId = "0100000000ABCD00";
    const std::string userId = pc::FakeBackend::kUserId;
    writeFile(swRoot / "official" / titleId / "name.txt", "Jeu officiel test");
    writeFile(swRoot / "official" / titleId / userId / "save.bin", randomData(40000, 2));
    fs::create_directories(swRoot / "official" / "0100000000EEEE00");  // jeu sans save
    pc::FakeBackend backend(swRoot);

    const fs::path pcRoot = work / pc::pathFromUtf8("pc é");
    pc::GameConfig dusklight;
    dusklight.id = "11111111";
    dusklight.name = "Dusklight";
    dusklight.loc.kind = agent::Location::Kind::Sd;
    dusklight.loc.path = "sdmc:/switch/dusklight/saves";
    dusklight.pcDir = pc::pathToUtf8(pcRoot / "Dusklight" / "saves");
    const fs::path duskPc = pc::pathFromUtf8(dusklight.pcDir);
    const fs::path backups = work / "pc-backups" / "Dusklight";

    pc::GameConfig official;
    official.id = "22222222";
    official.name = "Jeu officiel test";
    official.loc.kind = agent::Location::Kind::Official;
    official.loc.titleId = titleId;
    official.loc.userId = userId;
    official.pcDir = pc::pathToUtf8(pcRoot / "Officiel");

    testCrypto();
    testI18n();
    testQr();
    testPng();
    testDsMedia();
    testChannel(47935);
    testSpeed(47936);
    {
        std::string shown;
        bool allLocal = true;
        for (const auto& ip : pc::localIPv4Addresses()) {
            shown += (shown.empty() ? "" : ", ") + ip;
            allLocal = allLocal && net::isLocalAddress(ip);
        }
        check(allLocal, "adresse IP du PC affichee : " + (shown.empty() ? std::string("aucune") : shown));
    }

    // --- Connexion : le PC et la fausse Switch sont déjà associés (clé commune).
    std::cout << "Connexion" << std::endl;
    const secure::Identity pcMe{secure::newId(), "PC de test"};
    const secure::Identity swMe{secure::newId(), "Fausse Switch test"};
    const crypto::Key testKey = randomKey();
    pc::Engine engine;
    {
        pc::EngineSecurity security;
        security.pcId = pcMe.id;
        security.keyFor = [swId = swMe.id, testKey](const std::string& id, crypto::Key& key) {
            if (id != swId) return false;
            key = testKey;
            return true;
        };
        engine.setSecurity(security);
    }
    check(engine.start("127.0.0.1", kPorts, "PC de test", err), "le PC ecoute " + err);

    std::cout << "Securite de la connexion" << std::endl;
    {
        auto attempt = [&](const secure::Identity& who, const secure::KeyLookup& keys, std::string& why) {
            auto conn = net::TcpStream::connectTo("127.0.0.1", kPorts.tcp, why);
            secure::Identity server;
            return conn ? secure::openSession(*conn, who, keys, server, why) : secure::Result::Error;
        };
        std::string why;
        const secure::Identity stranger{secure::newId(), "Switch inconnue"};
        check(attempt(stranger, keyOf(pcMe.id, randomKey()), why) == secure::Result::NotPaired,
              "Switch non associee : refusee (" + why + ")");
        why.clear();
        check(attempt(swMe, keyOf(pcMe.id, randomKey()), why) == secure::Result::WrongKey,
              "appareil qui reprend l'identifiant de la Switch sans sa cle : refuse (" + why + ")");
        why.clear();
        check(attempt(swMe, keyOf(secure::newId(), testKey), why) == secure::Result::NotPaired,
              "la Switch ne parle pas a un PC qu'elle ne connait pas");
        auto old = net::TcpStream::connectTo("127.0.0.1", kPorts.tcp, why);
        std::string pcName;
        why.clear();
        const bool legacy = old && proto::sendHello(*old, "Ancienne Switch") && proto::recvHello(*old, pcName, why);
        check(!legacy && why.find("ncompatible") != std::string::npos,
              "ancienne app Switch : « versions incompatibles » (" + why + ")");
        old.reset();
        check(!engine.status().connected, "aucune de ces connexions n'est acceptee");
    }

    FakeSwitch fake(backend, kPorts, swMe, keyOf(pcMe.id, testKey));
    fake.start();
    check(waitConnected(engine, true), "la fausse Switch se connecte");
    check(engine.status().peerName == "Fausse Switch test", "nom de la Switch recu");

    // --- Listes
    std::cout << "Listes" << std::endl;
    auto call = [&](proto::Op op, std::vector<std::string> a) {
        return runJob(engine, [op, a](pc::JobContext& ctx) {
            Result r;
            r.ok = ctx.call(op, a, r.response, r.err);
            return r;
        });
    };
    Result r = call(proto::Op::ListProfiles, {});
    check(r.ok && r.response.ok() && r.response.rows.size() == 1, "liste des profils");
    r = call(proto::Op::ListTitles, {userId});
    check(r.ok && r.response.rows.size() == 1 && r.response.rows[0][1] == "Jeu officiel test", "liste des jeux");
    r = call(proto::Op::ListDir, {"sdmc:/switch"});
    check(r.ok && r.response.ok() && !r.response.rows.empty() && r.response.rows[0][0] == "dusklight",
          "parcours de la carte SD");
    r = call(proto::Op::ListDir, {"sdmc:/../.."});
    check(r.ok && r.response.status == proto::Status::Refused, "chemin SD avec .. refuse");
    r = call(proto::Op::Describe, {"sd", "sdmc:/atmosphere/contents"});
    check(r.ok && r.response.status == proto::Status::Refused, "dossier systeme refuse");
    r = call(proto::Op::Describe, {"sd", "sdmc:/switch"});
    check(r.ok && r.response.status == proto::Status::Refused, "dossier trop haut refuse");

    auto describe = [&](const pc::GameConfig& g) {
        return runJob(engine, [g](pc::JobContext& ctx) {
            Result res;
            res.ok = pc::describeSwitch(ctx, g.loc, res.info, res.busy, res.err);
            return res;
        });
    };
    auto pull = [&](const pc::GameConfig& g, int keep = 3) {
        return runJob(engine, [g, backups, keep](pc::JobContext& ctx) {
            Result res;
            res.ok = pc::pullToPc(ctx, g, backups, keep, res.hash, res.note, res.err);
            return res;
        });
    };
    auto push = [&](const pc::GameConfig& g) {
        return runJob(engine, [g](pc::JobContext& ctx) {
            Result res;
            res.ok = pc::pushToSwitch(ctx, g, res.hash, res.note, res.err);
            return res;
        });
    };
    auto state = [&](const pc::GameConfig& g) {
        pc::GameState st;
        std::string e;
        st.pcKnown = pc::describePc(g.pcDir, g.loc, st.pc, e);
        const Result d = describe(g);
        st.swKnown = d.ok;
        st.sw = d.info;
        return st;
    };

    // --- Jeu homebrew (carte SD)
    std::cout << "Jeu homebrew (Dusklight)" << std::endl;
    r = describe(dusklight);
    check(r.ok && r.info.exists && r.info.files == 2, "etat de la save Switch (2 fichiers)");
    check(pc::verdictOf(dusklight, state(dusklight)) == pc::Verdict::OnlySwitch, "statut : seulement sur la Switch");

    r = pull(dusklight);
    check(r.ok, "recuperation Switch -> PC " + r.err);
    check(dirHash(duskPc) == dirHash(dusk), "save PC identique a la Switch");
    check(!fs::exists(pc::pathFromUtf8(dusklight.pcDir + ".mistyfile-incoming")), "dossier temporaire PC supprime");
    dusklight.lastHash = r.hash;
    check(pc::verdictOf(dusklight, state(dusklight)) == pc::Verdict::UpToDate, "statut : a jour");

    writeFile(duskPc / "slot0.sav", randomData(150000, 3));
    check(pc::verdictOf(dusklight, state(dusklight)) == pc::Verdict::PcNewer, "statut : PC plus recent");
    r = push(dusklight);
    check(r.ok, "envoi PC -> Switch " + r.err);
    check(dirHash(dusk) == dirHash(duskPc), "save Switch identique au PC");
    const fs::path swBackups = swRoot / "backups" / dusklight.loc.key();
    check(countSubdirs(swBackups) == 1, "copie de securite faite sur la Switch");
    check(!fs::exists(swRoot / "tmp" / "incoming"), "dossier temporaire Switch supprime");
    dusklight.lastHash = r.hash;

    writeFile(dusk / "slot1.sav", randomData(5000, 4));
    check(pc::verdictOf(dusklight, state(dusklight)) == pc::Verdict::SwitchNewer, "statut : Switch plus recente");
    r = pull(dusklight);
    check(r.ok && countSubdirs(backups) == 1, "recuperation + copie de securite sur le PC");
    dusklight.lastHash = r.hash;

    writeFile(dusk / "slot1.sav", randomData(5000, 5));
    writeFile(duskPc / "slot0.sav", randomData(1000, 6));
    check(pc::verdictOf(dusklight, state(dusklight)) == pc::Verdict::Conflict, "statut : conflit");

    for (int i = 0; i < 4; ++i) {
        writeFile(duskPc / "slot0.sav", randomData(1000, 10 + i));
        push(dusklight);
        writeFile(dusk / "slot0.sav", randomData(1000, 20 + i));
        pull(dusklight);
    }
    check(countSubdirs(backups) == 3, "le PC garde 3 copies (reglage du test)");
    check(countSubdirs(swBackups) == 5, "la Switch garde 5 copies");
    writeFile(dusk / "slot0.sav", randomData(1000, 40));
    r = pull(dusklight, 0);
    check(r.ok && countSubdirs(backups) == 0 && dirHash(duskPc) == dirHash(dusk),
          "copies desactivees (0) : save recuperee, aucune copie gardee sur le PC");

    // --- Jeu officiel
    std::cout << "Jeu officiel" << std::endl;
    r = pull(official);
    check(r.ok && dirHash(pc::pathFromUtf8(official.pcDir)) == dirHash(swRoot / "official" / titleId / userId),
          "recuperation d'une save officielle " + r.err);
    writeFile(pc::pathFromUtf8(official.pcDir) / "save.bin", randomData(40000, 7));
    writeFile(swRoot / "official" / titleId / "busy", "");
    r = describe(official);
    check(r.ok && r.busy, "jeu ouvert detecte");
    r = push(official);
    check(!r.ok && r.err.find("running") != std::string::npos, "envoi refuse quand le jeu est ouvert");
    fs::remove(swRoot / "official" / titleId / "busy");
    r = push(official);
    check(r.ok && dirHash(swRoot / "official" / titleId / userId) == dirHash(pc::pathFromUtf8(official.pcDir)),
          "envoi d'une save officielle " + r.err);
    pc::GameConfig noSave = official;
    noSave.loc.titleId = "0100000000EEEE00";
    r = push(noSave);
    check(!r.ok && r.err.find("No save data yet") != std::string::npos, "jeu sans save : message clair");

    // --- Choix du sens de copie (boutons "Mettre à jour", "Envoyer", "Récupérer")
    std::cout << "Boutons" << std::endl;
    {
        using pc::SyncAction;
        using pc::SyncMode;
        using pc::Verdict;
        bool ok = false;
        std::string why;
        check(pc::decideSync(SyncMode::Smart, Verdict::PcNewer, true, true, ok, why) == SyncAction::Push,
              "Mettre a jour : PC plus recent -> envoi");
        check(pc::decideSync(SyncMode::Smart, Verdict::OnlySwitch, false, true, ok, why) == SyncAction::Pull,
              "Mettre a jour : seulement sur la Switch -> recuperation");
        check(pc::decideSync(SyncMode::Smart, Verdict::Conflict, true, true, ok, why) == SyncAction::Nothing && !ok,
              "Mettre a jour : conflit -> rien, signale");
        check(pc::decideSync(SyncMode::Smart, Verdict::UpToDate, true, true, ok, why) == SyncAction::Nothing && ok,
              "Mettre a jour : deja a jour -> rien, normal");
        check(pc::decideSync(SyncMode::Push, Verdict::Conflict, true, true, ok, why) == SyncAction::Push,
              "Envoyer : conflit -> envoi force");
        check(pc::decideSync(SyncMode::Pull, Verdict::Conflict, true, true, ok, why) == SyncAction::Pull,
              "Recuperer : conflit -> recuperation forcee");
        check(pc::decideSync(SyncMode::Push, Verdict::OnlySwitch, false, true, ok, why) == SyncAction::Nothing && !ok,
              "Envoyer sans save PC -> refuse");
        check(pc::decideSync(SyncMode::Pull, Verdict::OnlyPc, true, false, ok, why) == SyncAction::Nothing && !ok,
              "Recuperer sans save Switch -> refuse");
    }

    // --- Garde-fous côté PC
    std::cout << "Garde-fous" << std::endl;
    pc::GameConfig empty = dusklight;
    empty.pcDir = pc::pathToUtf8(work / "vide");
    fs::create_directories(work / "vide");
    r = push(empty);
    check(!r.ok, "dossier PC vide : envoi refuse (" + r.err + ")");
    // Save Switch piégée : un programme dedans n'arrive jamais sur le PC.
    {
        pc::GameConfig trap = dusklight;
        trap.loc.path = "sdmc:/switch/piege/saves";
        trap.pcDir = pc::pathToUtf8(pcRoot / "Piege");
        writeFile(swRoot / "sd" / "switch" / "piege" / "saves" / "slot0.sav", randomData(2000, 21));
        writeFile(swRoot / "sd" / "switch" / "piege" / "saves" / "data" / "Update.EXE", randomData(500, 22));
        r = pull(trap);
        check(!r.ok && r.err.find("Update.EXE") != std::string::npos,
              "programme dans une save Switch : refuse (" + r.err + ")");
        check(!fs::exists(pcRoot / "Piege") && !fs::exists(pc::pathFromUtf8(trap.pcDir + ".mistyfile-incoming")),
              "programme refuse : rien n'est ecrit sur le PC");
        check(pc::isRunnableFile("a/b.lnk") && pc::isRunnableFile("x.Ps1") && !pc::isRunnableFile("slot.sav") &&
                  !pc::isRunnableFile("exe/save.dat") && !pc::isRunnableFile("dll"),
              "types de fichiers lances par Windows reconnus");
    }
    check(!isSafeRelativePath("con") && !isSafeRelativePath("a/NUL.txt") && !isSafeRelativePath("Com1") &&
              !isSafeRelativePath("a/b.") && !isSafeRelativePath("a /b") && isSafeRelativePath("console.sav") &&
              isSafeRelativePath("com10/x") && isSafeRelativePath("a/b.sav"),
          "noms detournes par Windows (CON, NUL.txt, point ou espace final) refuses");
    fs::path checked;
    check(!pc::checkPcDir("C:\\", checked, err), "disque entier refuse");
#ifdef _WIN32
    const std::string home = pc::pathToUtf8(fs::path(_wgetenv(L"USERPROFILE")));
    check(!pc::checkPcDir(home, checked, err), "dossier utilisateur refuse");
    check(!pc::checkPcDir(home + "\\Documents", checked, err), "Documents refuse");
    check(pc::checkPcDir(home + "\\Documents\\Jeu\\saves", checked, err), "sous-dossier de Documents accepte");
    const fs::path roaming = _wgetenv(L"APPDATA");
    check(!pc::checkPcDir(pc::pathToUtf8(roaming / "Microsoft" / "Windows" / "Start Menu" / "Programs" / "Startup"),
                          checked, err),
          "dossier de demarrage automatique de Windows refuse");
    check(!pc::checkPcDir(pc::pathToUtf8(fs::path(_wgetenv(L"SystemRoot")) / "Temp" / "jeu"), checked, err),
          "dossier dans Windows refuse");
    check(!pc::checkPcDir(pc::pathToUtf8(fs::path(_wgetenv(L"ProgramFiles")) / "Jeu"), checked, err),
          "dossier dans Program Files refuse");
    check(pc::checkPcDir(pc::pathToUtf8(roaming / "Ryujinx" / "bis" / "user" / "save" / "0001"), checked, err),
          "save d'emulateur dans AppData acceptee");
    check(!pc::checkPcDir(pc::pathToUtf8(roaming / "Microsoft" / "Word" / "STARTUP"), checked, err) &&
              !pc::checkPcDir(home + "\\Documents\\WindowsPowerShell", checked, err) &&
              !pc::checkPcDir(home + "\\.ssh", checked, err),
          "complements Office, profils PowerShell et cles SSH refuses");
    {
        // Le même dossier, écrit autrement : nom court (PROGRA~1) ou jonction.
        const fs::path programs = _wgetenv(L"ProgramFiles");
        wchar_t shortName[MAX_PATH] = {};
        const DWORD n = GetShortPathNameW(programs.c_str(), shortName, MAX_PATH);
        if (n > 0 && n < MAX_PATH && fs::path(shortName) != programs) {
            check(!pc::checkPcDir(pc::pathToUtf8(fs::path(shortName) / "Jeu"), checked, err),
                  "Program Files ecrit en nom court (" + pc::pathToUtf8(shortName) + ") : refuse");
        }
        const fs::path link = work / "lien-programmes";
        const std::wstring cmd = L"cmd /c mklink /J \"" + link.wstring() + L"\" \"" + programs.wstring() + L"\" >nul";
        if (_wsystem(cmd.c_str()) == 0 && fs::exists(link)) {
            check(!pc::checkPcDir(pc::pathToUtf8(link / "Jeu"), checked, err),
                  "jonction vers Program Files : refusee");
            // RemoveDirectoryW enlève la jonction elle-même, jamais le contenu de sa cible.
            RemoveDirectoryW(link.c_str());
            std::error_code ec;
            check(!fs::exists(fs::symlink_status(link, ec)) && fs::exists(programs),
                  "jonction supprimee sans toucher a sa cible");
        }
    }
#endif

    // --- Images des jeux
    std::cout << "Images" << std::endl;
    err.clear();
    std::string jpeg;
    {
        pc::Image img;
        img.width = img.height = 64;
        img.rgba.resize(64 * 64 * 4);
        for (size_t i = 0; i < img.rgba.size(); i += 4) {
            img.rgba[i] = 200;
            img.rgba[i + 1] = 40;
            img.rgba[i + 2] = 90;
            img.rgba[i + 3] = 255;
        }
        check(pc::encodeJpeg(img, jpeg, err) && jpeg.size() > 100, "image JPEG de test " + err);
    }
    writeFile(swRoot / "sd" / "switch" / "dusklight" / "dusklight.nro", makeNro(jpeg));
    writeFile(swRoot / "official" / titleId / "icon.jpg", jpeg);
    auto iconOf = [&](const std::string& kind, const std::string& arg) {
        return runJob(engine, [kind, arg](pc::JobContext& ctx) {
            Result res;
            res.ok = ctx.callBlob(proto::Op::GetIcon, {kind, arg}, res.response, res.note, res.err);
            return res;
        });
    };
    r = iconOf("nro", "sdmc:/switch/dusklight/dusklight.nro");
    check(r.ok && r.response.ok() && r.note == jpeg, "image d'un homebrew (.nro) lue sur la Switch " + r.err);
    r = iconOf("title", titleId);
    check(r.ok && r.response.ok() && r.note == jpeg, "image d'un jeu installe lue sur la Switch " + r.err);
    r = iconOf("nro", "sdmc:/../x.nro");
    check(r.ok && r.response.status == proto::Status::Refused, "chemin d'image avec .. refuse");
    r = iconOf("nro", "sdmc:/switch/dusklight/saves/slot0.sav");
    check(r.ok && !r.response.ok(), "fichier qui n'est pas un .nro refuse");
    {
        pc::Image decoded;
        check(pc::decodeImage(jpeg, pc::kIconSize, decoded, err) && decoded.width == 256 && decoded.height == 256 &&
                  decoded.rgba.size() == 256u * 256u * 4u,
              "image decodee en 256 x 256 " + err);
        const fs::path iconFile = work / "icon.rgba";
        pc::Image reloaded;
        check(pc::saveIcon(iconFile, decoded, err) && pc::loadIcon(iconFile, reloaded) &&
                  reloaded.rgba == decoded.rgba,
              "image enregistree puis relue");
    }
    {
        // Décodeur JPEG de la Switch (mode Google Drive) face à l'image d'origine : un dégradé
        // aux côtés qui ne sont pas des multiples de 16 (bords des blocs).
        pc::Image src;
        src.width = 77;
        src.height = 53;
        src.rgba.resize(static_cast<size_t>(src.width) * src.height * 4);
        for (int y = 0; y < src.height; ++y) {
            for (int x = 0; x < src.width; ++x) {
                uint8_t* p = &src.rgba[(static_cast<size_t>(y) * src.width + x) * 4];
                p[0] = static_cast<uint8_t>(x * 3);
                p[1] = static_cast<uint8_t>(y * 4);
                p[2] = static_cast<uint8_t>(255 - x * 2);
                p[3] = 255;
            }
        }
        std::string grad;
        check(pc::encodeJpeg(src, grad, err), "degrade JPEG " + err);
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;
        const bool decoded = jpeg::decode(grad, 1024, w, h, rgba);
        double diff = 0;
        if (decoded && w == src.width && h == src.height && rgba.size() == src.rgba.size()) {
            for (size_t i = 0; i < rgba.size(); ++i) diff += std::abs(int(rgba[i]) - int(src.rgba[i]));
            diff /= double(rgba.size());
        }
        check(decoded && w == 77 && h == 53 && diff < 4.0, "JPEG decode par MistyFile (ecart " + std::to_string(diff) + ")");
        check(jpeg::decode(jpeg, 1024, w, h, rgba) && w == 64 && rgba[0] > 185 && rgba[0] < 215 && rgba[1] < 55 &&
                  rgba[3] == 255,
              "JPEG uni decode");
        check(!jpeg::decode(grad, 64, w, h, rgba), "JPEG plus grand que la limite refuse");
        check(!jpeg::decode(grad.substr(0, grad.size() / 2), 1024, w, h, rgba), "JPEG coupe refuse");
        check(!jpeg::decode(std::string(), 1024, w, h, rgba) && !jpeg::decode(randomData(4000, 3), 1024, w, h, rgba),
              "fichier qui n'est pas un JPEG refuse");
        std::string progressive = grad;
        const size_t sof = progressive.find("\xFF\xC0", 0, 2);
        if (sof != std::string::npos) progressive[sof + 1] = '\xC2';
        check(sof != std::string::npos && !jpeg::decode(progressive, 1024, w, h, rgba), "JPEG progressif refuse");
        {
            // Image décodée deux fois (passage répété) : refusé, le travail reste borné.
            const size_t sos = grad.find("��", 0, 2), eoi = grad.rfind("��", std::string::npos, 2);
            const bool found = sos != std::string::npos && eoi != std::string::npos && sos < eoi;
            const std::string twice =
                found ? grad.substr(0, eoi) + grad.substr(sos, eoi - sos) + grad.substr(eoi) : std::string();
            check(found && !jpeg::decode(twice, 1024, w, h, rgba), "JPEG au passage repete refuse");
        }
        // Octets au hasard dans les données : jamais de plantage.
        std::mt19937 rng(7);
        for (int i = 0; i < 300; ++i) {
            std::string bad = grad;
            for (int k = 0; k < 8; ++k) bad[rng() % bad.size()] = static_cast<char>(rng());
            jpeg::decode(bad, 1024, w, h, rgba);
        }
        check(true, "JPEG abimes sans plantage");
    }

    // --- Coupures
    std::cout << "Coupures reseau" << std::endl;
    writeFile(dusk / "big.bin", randomData(8 * 1024 * 1024, 8));
    const std::string pcBefore = dirHash(duskPc);
    fake.stop();
    check(waitConnected(engine, false), "deconnexion detectee");
    fake.start("Envoi");
    check(waitConnected(engine, true), "reconnexion");
    r = pull(dusklight);
    check(!r.ok, "coupure pendant la recuperation : echec signale (" + r.err + ")");
    check(dirHash(duskPc) == pcBefore, "save PC intacte apres la coupure");
    check(!fs::exists(pc::pathFromUtf8(dusklight.pcDir + ".mistyfile-incoming")), "dossier temporaire PC nettoye");
    check(waitConnected(engine, false), "connexion fermee par le PC");

    fake.stop();
    fake.start("Reception");
    check(waitConnected(engine, true), "reconnexion");
    writeFile(duskPc / "big.bin", randomData(8 * 1024 * 1024, 9));
    const std::string swBefore = dirHash(dusk);
    r = push(dusklight);
    check(!r.ok, "coupure pendant l'envoi : echec signale (" + r.err + ")");
    check(dirHash(dusk) == swBefore, "save Switch intacte apres la coupure");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    check(!fs::exists(swRoot / "tmp" / "incoming"), "dossier temporaire Switch nettoye");
    fake.stop();

    // --- Configuration
    std::cout << "Configuration" << std::endl;
    err.clear();
    pc::Config cfg;
    cfg.app.pcName = "Mon PC";
    cfg.app.backupsToKeep = 7;
    cfg.app.homeMode = "cloud";
    pc::GameConfig g = dusklight;
    g.name = u8"Zelda \u2013 \u00c9p\u00e9e";
    g.backupsKeep = 2;
    cfg.games = {g, official};
    const fs::path cfgFile = work / "config.ini";
    check(cfg.save(cfgFile, err), "enregistrement " + err);
    check(cfg.save(cfgFile, err), "reenregistrement (remplace le fichier) " + err);
    pc::Config loaded;
    check(loaded.load(cfgFile, err) && loaded.games.size() == 2 && loaded.games[0].name == g.name &&
              loaded.games[0].pcDir == g.pcDir && loaded.games[1].loc.kind == agent::Location::Kind::Official &&
              loaded.games[1].loc.userId == userId && loaded.app.backupsToKeep == 7,
          "relecture identique (accents compris)");
    check(loaded.games[0].backupsKeep == 2 && loaded.games[1].backupsKeep == -1 && loaded.app.homeMode == "cloud",
          "copies propres a un jeu et dernier mode de l'accueil relus");

    // --- Pilotage depuis la Switch (connexion "contrôle") : le contrôleur de l'app PC,
    // son serveur, la fausse Switch (connexion agent) et le modèle de l'app Switch.
    std::cout << "Pilotage depuis la Switch" << std::endl;
    {
        err.clear();
        pc::Controller controller;
        pc::ControllerOptions co;
        co.localOnly = true;
        co.ports = kCtlPorts;
        co.dataDir = work / "ctl-data";
        co.pairingLockout = std::chrono::milliseconds(400);  // 30 s en vrai
        check(controller.start(co, err), "controleur du PC demarre " + err);
        pc::ControlServer server;
        check(server.start(controller, "127.0.0.1", kCtlPorts.control, "PC de test", err), "serveur de controle " + err);
        std::atomic<bool> stopTick{false};
        std::thread ticker([&] {
            while (!stopTick) {
                controller.tick();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
        // Association, comme la première fois sur une vraie Switch : le PC affiche un code,
        // on le tape sur la Switch (échange CPace : le code ne passe jamais sur le réseau).
        check(secure::normalizeCode("123 456") == "123456" && secure::normalizeCode("12345").empty() &&
                  secure::formatCode("123456") == "123 456",
              "saisie du code : chiffres gardes, 6 exactement");
        const secure::Identity swCtl{secure::newId(), "Switch test"};
        const secure::Identity swOther{secure::newId(), "Switch intruse"};
        const std::string pcCtlId = controller.identity().id;
        {
            auto conn = net::TcpStream::connectTo("127.0.0.1", kCtlPorts.control, err);
            secure::Identity pcSeen;
            std::string why;
            const auto r = conn ? secure::openSession(*conn, swCtl, keyOf(pcCtlId, randomKey()), pcSeen, why)
                                : secure::Result::Error;
            check(r == secure::Result::NotPaired, "pilotage ferme a une Switch non associee (" + why + ")");
        }
        // Demande d'association : renvoie la connexion et la demande vue par le PC.
        auto startPair = [&](const secure::Identity& who, secure::Pairing& pairing,
                             std::shared_ptr<pc::PairingRequest>& request, std::string& why) {
            auto conn = net::TcpStream::connectTo("127.0.0.1", kCtlPorts.control, why);
            if (!conn || !pairing.startClient(*conn, who, why)) return std::unique_ptr<net::TcpStream>();
            for (int i = 0; i < 150; ++i) {
                request = controller.pendingPairing();
                if (request && !request->finished && request->switchId == who.id) break;
                request.reset();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return request ? std::move(conn) : std::unique_ptr<net::TcpStream>();
        };
        auto waitFinished = [&](const std::shared_ptr<pc::PairingRequest>& request) {
            for (int i = 0; i < 150 && request && !request->finished; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            return request && request->finished.load();
        };
        auto wrongCode = [](const std::string& code) {
            std::string w = code;
            if (!w.empty()) w[0] = static_cast<char>('0' + (w[0] - '0' + 1) % 10);
            return w;
        };
        std::string firstCode;
        {
            secure::Pairing pairing;
            std::shared_ptr<pc::PairingRequest> request;
            std::string why;
            auto conn = startPair(swCtl, pairing, request, why);
            check(conn && request && request->code.size() == 6, "demande affichee sur le PC avec un code " + why);
            if (request) firstCode = request->code;
            controller.answerPairing(false);  // bouton « Refuser »
            waitFinished(request);
            const int r = conn ? pairing.finishClient(*conn, firstCode, why) : -9;
            check(r == -1 && why.find("refus") != std::string::npos,
                  "association refusee sur le PC : la Switch le sait (" + why + ")");
            check(controller.pairedSwitches().empty(), "refus : aucune cle gardee");
        }
        {
            secure::Pairing pairing;
            std::shared_ptr<pc::PairingRequest> request;
            std::string why;
            auto conn = startPair(swCtl, pairing, request, why);
            check(request && request->code == firstCode, "la meme Switch qui revient retrouve le meme code");
            conn.reset();  // annulée sur la Switch (B dans le clavier)
            check(waitFinished(request) && !request->success, "annulation sur la Switch : la demande se ferme sur le PC");
        }
        {
            secure::Pairing pairing;
            std::shared_ptr<pc::PairingRequest> request;
            std::string why;
            auto conn = startPair(swOther, pairing, request, why);
            const std::string code = request ? request->code : "";
            int r = conn ? pairing.finishClient(*conn, wrongCode(code), why) : -9;
            const bool firstWrong = r == 0 && pairing.triesLeft() == 2;
            check(firstWrong && request && request->triesLeft == 2,
                  "mauvais code : refuse, 2 essais restants des deux cotes (" + why + ")");
            r = pairing.finishClient(*conn, wrongCode(wrongCode(code)), why);
            r = r == 0 ? pairing.finishClient(*conn, wrongCode(wrongCode(wrongCode(code))), why) : r;
            check(r == -1 && controller.pairedSwitches().empty(),
                  "trois codes faux : association refusee (" + why + ")");
            waitFinished(request);
            check(why.find(" 1 s") != std::string::npos, "la Switch sait combien de temps attendre (" + why + ")");
            // Deviner le code en boucle : bloqué un moment après trois codes faux, même sous
            // une autre identité.
            secure::Pairing again;
            std::shared_ptr<pc::PairingRequest> next;
            std::string blocked;
            auto conn2 = startPair(swCtl, again, next, blocked);
            check(!conn2 && !next && !blocked.empty(),
                  "apres trois codes faux, plus d'association pendant un moment (" + blocked + ")");
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            secure::Pairing third;
            auto conn3 = startPair(swOther, third, next, why);
            check(next && next->code != code && next->triesLeft == secure::kMaxCodeTries,
                  "apres l'attente, le PC tire un nouveau code");
            const std::string newCode = next ? next->code : "";
            r = conn3 ? third.finishClient(*conn3, wrongCode(newCode), why) : -9;
            conn3.reset();
            waitFinished(next);
            secure::Pairing fourth;
            std::shared_ptr<pc::PairingRequest> same;
            auto conn4 = startPair(swCtl, fourth, same, why);
            check(r == 0 && same && same->code == newCode && same->triesLeft == 2,
                  "une autre identite ne redonne ni nouveau code ni nouveaux essais");
            conn4.reset();
            waitFinished(same);
        }
        secure::Pairing pairing;
        std::string pcCode, why;
        std::shared_ptr<pc::PairingRequest> request;
        auto pairConn = startPair(swCtl, pairing, request, why);
        pcCode = request ? request->code : "";
        int paired = pairConn ? pairing.finishClient(*pairConn, wrongCode(pcCode), why) : -9;
        check(paired == 0, "faute de frappe : on peut retaper le code (" + why + ")");
        paired = pairConn ? pairing.finishClient(*pairConn, secure::formatCode(pcCode), why) : -9;
        check(paired == 1, "bon code tape sur la Switch : associee");
        waitFinished(request);
        pairConn.reset();
        const auto pairedList = controller.pairedSwitches();
        check(pairedList.size() == 1 && pairedList[0].id == swCtl.id && pairedList[0].name == "Switch test",
              "Switch associee enregistree sur le PC");
        check(pairing.peer().id == pcCtlId, "identite du PC recue par la Switch");
        const crypto::Key pairedKey = pairing.key();
        {
            crypto::Key pcKey{};
            check(controller.pairingKey(swCtl.id, pcKey) && pcKey == pairedKey,
                  "meme cle d'association des deux cotes (jamais transmise)");
        }
        {
            std::ifstream in(work / "ctl-data" / "pairings.ini", std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            check(text.find("dpapi:") != std::string::npos &&
                      text.find(crypto::toHex(pairedKey.data(), pairedKey.size())) == std::string::npos,
                  "cle d'association protegee par Windows (DPAPI), jamais ecrite en clair");
        }

        FakeSwitch agentSide(backend, kCtlPorts, swCtl, keyOf(pcCtlId, pairedKey));
        agentSide.start();

        remote::RemoteModel rm(backend);
        auto control = net::TcpStream::connectTo("127.0.0.1", kCtlPorts.control, err);
        secure::Identity pcSeenByCtl;
        const bool hello = control && secure::openSession(*control, swCtl, keyOf(pcCtlId, pairedKey), pcSeenByCtl, err) ==
                                          secure::Result::Ok;
        check(hello && control->encrypted() && pcSeenByCtl.name == controller.identity().name,
              "connexion de controle chiffree " + err);
        if (hello) rm.attach(std::move(control));
        auto until = [&](const std::function<bool()>& cond, int ms) {
            for (int waited = 0; waited < ms; waited += 20) {
                rm.service();
                if (cond()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return false;
        };
        check(until([&] { return rm.online() && rm.status().switchConnected; }, 5000), "la Switch voit l'etat du PC");

        model::NewGame ng;
        ng.name = "Dusklight";
        ng.sdPath = "sdmc:/switch/dusklight/saves";
        ng.pcDir = pc::pathToUtf8(work / "ctl-pc" / "Dusklight");
        const std::string id = rm.addGame(ng, err);
        check(!id.empty() && rm.find(id) != nullptr, "jeu ajoute depuis la Switch " + err);
        model::NewGame bad = ng;
        bad.pcDir = "C:\\";
        std::string badErr;
        const bool refused = rm.addGame(bad, badErr).empty();
        check(refused && !badErr.empty(), "ajout refuse : disque entier (" + badErr + ")");
        bad.pcDir = "\\\\192.0.2.1\\partage\\saves";
        badErr.clear();
        const bool networkRefused = rm.addGame(bad, badErr).empty();
        check(networkRefused && !badErr.empty(), "ajout refuse : dossier reseau (" + badErr + ")");
        auto game = [&] { return rm.find(id); };
        check(until([&] { return game() && game()->pending == 0 && game()->verdict == model::Verdict::OnlySwitch; },
                    8000),
              "statut vu sur la Switch : seulement sur la Switch");
        rm.sync(id, model::SyncMode::Smart);
        check(until([&] { return game() && game()->pending == 0 && game()->verdict == model::Verdict::UpToDate; },
                    20000),
              "« Mettre a jour » lance depuis la Switch : save recuperee sur le PC");
        check(dirHash(work / "ctl-pc" / "Dusklight") == dirHash(dusk), "save du PC identique a la Switch");
        check(until(
                  [&] {
                      const model::GameInfo* g = game();
                      if (!g || g->iconVersion == 0) return false;
                      const ui::IconImage* icon = rm.icon(id);
                      return icon && icon->version == g->iconVersion;
                  },
                  8000),
              "image trouvee automatiquement (.nro) et recue par la Switch");
        if (const ui::IconImage* icon = rm.icon(id)) {
            check(icon->width == 128 && icon->rgba.size() == 128u * 128u * 4u,
                  "image de 256 x 256 gardee en 128 x 128 sur la Switch (memoire, carte SD)");
        }
        check(game() && game()->iconSource == "auto", "source de l'image : automatique");

        // Hors ligne : la Switch garde le dernier état (jeux, réglages, images) sur sa carte SD.
        {
            const std::string cache = rm.exportCache();
            std::string iconData;
            if (const ui::IconImage* icon = rm.icon(id)) iconData = remote::RemoteModel::encodeIcon(*icon);
            remote::RemoteModel offline(backend);
            offline.loadIcon = [&](const std::string& gameId, ui::IconImage& image) {
                return gameId == id && remote::RemoteModel::decodeIcon(iconData, image);
            };
            check(offline.importCache(cache) && !offline.online() && offline.exportCache(true) == rm.exportCache(true),
                  "hors ligne : dernier etat relu a l'identique");
            const model::GameInfo* g = offline.find(id);
            check(g && g->name == "Dusklight" && g->verdict == model::Verdict::UpToDate && !offline.offlineSince().empty(),
                  "hors ligne : jeu, etat et date du dernier contact affiches");
            const ui::IconImage* saved = offline.icon(id);
            const ui::IconImage* live = rm.icon(id);
            check(saved && live && saved->version == live->version && saved->rgba == live->rgba,
                  "hors ligne : image relue depuis la carte SD (" + std::to_string(iconData.size()) + " octets)");
            check(!offline.importCache("pas un cache") && !rm.importCache(cache) && rm.offlineSince().empty(),
                  "cache illisible, ou PC connecte : ignore");
        }
        rm.setIcon(id, "none", "");
        check(until([&] { return game() && game()->iconVersion == 0 && game()->iconSource == "none"; }, 3000),
              "image par defaut choisie depuis la Switch");

        bool listed = false;
        ui::Rows pcRows;
        rm.listPc("", false, [&](bool ok, const std::string&, const ui::Rows& rows) {
            listed = ok;
            pcRows = rows;
        });
        check(until([&] { return listed; }, 3000) && !pcRows.empty(), "dossiers du PC parcourus depuis la Switch");
        // Chemins réseau : Windows y enverrait l'identité de l'utilisateur.
        bool answered = false, networkOk = true;
        rm.listPc("\\\\192.0.2.1\\partage", false, [&](bool ok, const std::string&, const ui::Rows&) {
            answered = true;
            networkOk = ok;
        });
        check(until([&] { return answered; }, 3000) && !networkOk, "dossier reseau (\\\\serveur\\partage) refuse");
        const bool specialRefused = !rm.updateGame(id, "pc", {"\\\\?\\C:\\Jeux\\saves"}, err);
        check(specialRefused && !err.empty(), "chemin special (\\\\?\\) refuse depuis la Switch (" + err + ")");
        bool sdListed = false;
        rm.listSd("sdmc:/switch", [&](bool ok, const std::string&, const ui::Rows& rows) {
            sdListed = ok && !rows.empty();
        });
        check(until([&] { return sdListed; }, 1000), "carte SD de la Switch parcourue en local");

        check(rm.updateGame(id, "name", {"Dusk"}, err) && game() && game()->name == "Dusk", "renomme depuis la Switch");
        check(!rm.updateGame(id, "pc", {"C:\\"}, err) && !err.empty(), "dossier PC dangereux refuse");
        // Copies de sécurité propres au jeu : choisies sur la Switch, gardées par le PC, renvoyées à la Switch.
        check(game() && game()->backupsKeep == -1, "copies du jeu : reglage general au depart");
        err.clear();
        check(rm.updateGame(id, "backups", {"2"}, err) && game() && game()->backupsKeep == 2,
              "copies du jeu choisies depuis la Switch (2) " + err);
        {
            bool allRefused = true;
            for (const char* bad : {"101", "-2", "abc", "", "1.5", "0x5", "9999"}) {
                allRefused = allRefused && !rm.updateGame(id, "backups", {bad}, err);
            }
            check(allRefused && game() && game()->backupsKeep == 2, "copies du jeu : valeurs invalides refusees");
        }
        check(rm.updateGame(id, "backups", {"0"}, err) && game() && game()->backupsKeep == 0, "copies du jeu : aucune");
        check(rm.updateGame(id, "backups", {"-1"}, err) && game() && game()->backupsKeep == -1,
              "copies du jeu : retour au reglage general");
        model::Settings settings = rm.settings();
        settings.backupsToKeep = 4;
        check(rm.setSettings(settings, err) && rm.settings().backupsToKeep == 4, "reglages changes depuis la Switch");
        settings = rm.settings();
        settings.language = "fr";
        check(rm.setSettings(settings, err) && rm.settings().language == "fr" && std::string(i18n::language()) == "fr",
              "langue choisie sur la Switch : appliquee au PC");
        settings.language = "en";
        check(rm.setSettings(settings, err) && std::string(i18n::language()) == "en", "retour a l'anglais");
        rm.removeGame(id);
        check(rm.find(id) == nullptr, "jeu retire depuis la Switch");

        // Veille de la Switch : son ancienne liaison reste ouverte côté PC (coupée sans prévenir),
        // puis la même Switch revient. Elle doit être servie tout de suite, pas rester bloquée.
        {
            remote::RemoteModel rm2(backend);
            auto again = net::TcpStream::connectTo("127.0.0.1", kCtlPorts.control, err);
            secure::Identity seen2;
            const bool ok2 = again && secure::openSession(*again, swCtl, keyOf(pcCtlId, pairedKey), seen2, err) ==
                                          secure::Result::Ok;
            check(ok2, "retour de veille : la meme Switch remplace son ancienne liaison " + err);
            if (ok2) rm2.attach(std::move(again));
            bool online2 = false;
            for (int waited = 0; ok2 && waited < 3000 && !online2; waited += 20) {
                rm2.service();
                online2 = rm2.online();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            check(online2, "retour de veille : pilotage repris");
            rm2.detach();
        }
        rm.detach();
        {
            auto back = net::TcpStream::connectTo("127.0.0.1", kCtlPorts.control, err);
            secure::Identity seen3;
            if (back && secure::openSession(*back, swCtl, keyOf(pcCtlId, pairedKey), seen3, err) == secure::Result::Ok) {
                rm.attach(std::move(back));
            }
        }
        check(until([&] { return rm.online(); }, 3000), "pilotage rouvert ensuite " + err);

        // « Déconnecter » dans les paramètres du PC : les deux connexions sont coupées tout de suite.
        check(!agentSide.ended() && rm.attached(), "Switch toujours connectee avant « Deconnecter »");
        controller.forgetSwitch(swCtl.id);
        check(until([&] { return rm.takeLost() || !rm.attached(); }, 4000), "« Deconnecter » : pilotage coupe");
        for (int i = 0; i < 200 && !agentSide.ended(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(agentSide.ended(), "« Deconnecter » : connexion agent coupee par le PC");
        rm.detach();
        {
            auto conn = net::TcpStream::connectTo("127.0.0.1", kCtlPorts.control, err);
            secure::Identity pcSeen;
            std::string why2;
            check(conn && secure::openSession(*conn, swCtl, keyOf(pcCtlId, pairedKey), pcSeen, why2) ==
                              secure::Result::NotPaired,
                  "Switch deconnectee sur le PC : plus aucun acces (nouveau code necessaire)");
        }
        server.stop();
        agentSide.stop();
        stopTick = true;
        ticker.join();
        controller.stop();
    }

    engine.stop();

    // --- Mode Google Drive, avec un faux Google (sans Internet).
    testN3ds(work);
    selftest::testCloud(work / "cloud", 47970, check);

    net::cleanup();
    std::cout << std::endl << (g_failures == 0 ? "TOUT EST OK" : std::to_string(g_failures) + " ECHEC(S)") << std::endl;
    return g_failures == 0 ? 0 : 1;
}
