// Essai de l'app 3DS par elle-même (`make TEST=1` -> MistyFileTest.3dsx), prévu pour un émulateur :
// les vrais services de la console, le vrai dessin et les vrais écrans, sans personne aux commandes.
// Le PC tient l'autre côté (mistyfile-uitest-3ds --serve). Résultats dans sdmc:/essai/ : journal.txt
// et captures des deux écrans (pixels bruts).
//
// Ce programme remplace des saves : il s'arrête tout de suite si le PC n'a pas préparé la carte SD.

#include <3ds.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <thread>

#include "canvas_ctr.hpp"
#include "console_app.hpp"
#include "crypto.hpp"
#include "ctr_fs.hpp"
#include "ctr_host.hpp"
#include "http1.hpp"
#include "https_ctr.hpp"
#include "i18n.hpp"
#include "net.hpp"
#include "ui.hpp"
#include "version.hpp"

extern "C" {
u32 __stacksize__ = 256 * 1024;
}

namespace {

using namespace sb;

std::string g_log;
int g_failures = 0;

void say(const std::string& line) {
    g_log += line + "\n";
    ctr::writeText("/essai/journal.txt", g_log);
}
void check(bool ok, const std::string& what) {
    if (!ok) ++g_failures;
    say((ok ? "  OK     " : "  ECHEC  ") + what);
}
std::string ms(u64 from) { return " (" + std::to_string(osGetTime() - from) + " ms)"; }

class TestHost : public ctr::CtrHost {
public:
    using CtrHost::CtrHost;
    bool askIp(const std::string&, std::string& out) override {
        out = "127.0.0.1";
        return true;
    }
    bool askCode(const std::string& header, const std::string&, std::string& out) override {
        say("  code demande : " + header);
        for (int i = 0; i < 200; ++i) {
            out = ctr::readText("/essai/code.txt");
            if (out.size() >= 6) break;
            svcSleepThread(50 * 1000000LL);
        }
        out.resize(std::min<size_t>(out.size(), 6));
        return true;
    }
    bool keyboard(const std::string&, const std::string&, std::string& out) override {
        out = typed;
        return true;
    }
    std::string typed;
};

struct Bench {
    ctr::CtrCanvas& canvas;
    compact::ConsoleApp& app;
    compact::Ui& ui;
    double seconds = 0;
    std::set<std::string> cut;

    void draw() {
        canvas.frame([this] { ui.draw(); });
        if (ui.overflowed()) cut.insert(std::string(i18n::language()) + " | " + ui.title() + " | " + ui.selected());
    }
    void frame(uint32_t down = 0) {
        aptMainLoop();
        compact::Input in;
        in.down = in.held = down;
        in.seconds = seconds += 1.0 / 60.0;
        app.update();
        ui.update(in);
        if (ui.needsDraw()) draw();
        else gspWaitForVBlank();
    }
    void press(uint32_t b) {
        frame(b);
        for (int i = 0; i < 3; ++i) frame();
    }
    void tab(int index) {  // au stylet
        aptMainLoop();
        compact::Input in;
        in.touching = true;
        in.x = 40.0f + 80.0f * static_cast<float>(index);
        in.y = 225.0f;
        in.seconds = seconds += 1.0 / 60.0;
        app.update();
        ui.update(in);
        for (int i = 0; i < 3; ++i) frame();
    }
    bool pick(const std::string& id) {
        if (!ui.select(id)) {
            std::string rows;
            for (const auto& r : ui.rows()) rows += " [" + r.id + "]";
            say("         pas de ligne " + id + " :" + rows);
            return false;
        }
        press(compact::kA);
        return true;
    }
    bool has(const std::string& id) const {
        for (const auto& r : ui.rows()) {
            if (r.id == id) return true;
        }
        return false;
    }
    template <class Done>
    bool until(Done done, int timeoutMs = 20000) {
        const u64 end = osGetTime() + static_cast<u64>(timeoutMs);
        while (osGetTime() < end) {
            frame();
            if (done()) return true;
        }
        return false;
    }
    const model::GameInfo* game(const std::string& name) {
        for (const auto& g : app.model().games()) {
            if (g.name == name) return &g;
        }
        return nullptr;
    }
    bool is(const std::string& name, model::Verdict v) {
        const model::GameInfo* g = game(name);
        return g && g->pending == 0 && g->verdict == v;
    }
    // Pixels des deux écrans : la même image dessinée deux fois, puis relue dans la mémoire vidéo.
    void shot(const std::string& name) {
        for (int i = 0; i < 4; ++i) {
            ui.redraw();
            draw();
            gspWaitForVBlank();
        }
        for (gfxScreen_t s : {GFX_TOP, GFX_BOTTOM}) {
            u16 w = 0, h = 0;
            const u8* fb = gfxGetFramebuffer(s, GFX_LEFT, &w, &h);
            ctr::writeText("/essai/" + name + (s == GFX_TOP ? ".haut" : ".bas"),
                           std::string(reinterpret_cast<const char*>(fb), static_cast<size_t>(w) * h * 3));
        }
    }
};

void testFiles(ctr::CtrHost& host) {
    say("Fichiers et chiffrement");
    const std::string text = "réglages\nligne 2\n";
    check(host.saveText("essai.txt", text) && host.loadText("essai.txt") == text && host.saveText("essai.txt", "") &&
              host.loadText("essai.txt").empty() && host.removeFile("essai.txt"),
          "petits fichiers : ecrits, remplaces, effaces");
    check(ctr::card().makeDirs("/essai/é/à") && ctr::card().isDir("/essai/é/à"), "dossiers aux noms accentues");
    ctr::card().removeTree("/essai/é");
    check(!ctr::card().isDir("/essai/é"), "dossiers effaces");
    uint8_t a[32] = {}, b[32] = {}, pa[32], pb[32], x[32], y[32];
    check(crypto::randomBytes(a, 32) && crypto::randomBytes(b, 32) && std::memcmp(a, b, 32) != 0, "hasard de la console");
    u64 t = osGetTime();
    crypto::x25519Base(pa, a);
    crypto::x25519Base(pb, b);
    crypto::x25519(x, a, pb);
    crypto::x25519(y, b, pa);
    check(std::memcmp(x, y, 32) == 0, "X25519 : quatre calculs" + ms(t));
    std::string data(1024 * 1024, 'x');
    uint8_t tag[16];
    t = osGetTime();
    crypto::aeadSeal(a, b, nullptr, 0, reinterpret_cast<const uint8_t*>(data.data()), data.size(),
                     reinterpret_cast<uint8_t*>(&data[0]), tag);
    check(crypto::aeadOpen(a, b, nullptr, 0, reinterpret_cast<const uint8_t*>(data.data()), data.size(), tag,
                           reinterpret_cast<uint8_t*>(&data[0])) &&
              data == std::string(1024 * 1024, 'x'),
          "chiffrer et dechiffrer 1 Mo" + ms(t));
    std::string secret, again;
    check(host.deviceSecret(secret) && host.deviceSecret(again) && secret == again, "identifiant de la console stable");
    say("  nom : " + host.deviceName());
    bool big = false;
    std::thread([&big] {
        volatile char stack[100 * 1024];
        stack[0] = 1;
        stack[sizeof(stack) - 1] = 2;
        big = stack[0] + stack[sizeof(stack) - 1] == 3;
    }).join();
    check(big, "pile des fils d'execution : plus de 100 Ko");
}

// Temps des étapes d'une copie, une par une, sur une save de 1 Mo.
void testSpeed(Bench& b) {
    say("Vitesse (1 Mo)");
    const std::string data(1024 * 1024, 'v');
    std::string err;
    u64 t = osGetTime();
    ctr::card().makeDirs("/essai/vitesse");
    ctr::writeText("/essai/vitesse/main", data);
    say("         ecrire sur la carte SD" + ms(t));
    t = osGetTime();
    Sha256 sha;
    sha.update(data.data(), data.size());
    sha.finish();
    say("         SHA-256" + ms(t));
    ctr::VolumeReader reader(ctr::card(), "/essai/vitesse");
    std::vector<Entry> entries;
    reader.list(entries, err);
    Sha256::Digest d;
    t = osGetTime();
    hashTree(reader, entries, d, err);
    say("         lire la carte SD et SHA-256" + ms(t));
    t = osGetTime();
    ctr::VolumeWriter writer(ctr::card(), "/essai");
    copyTree(reader, {{"main", false, data.size()}}, writer, err);
    say("         copier sur la carte SD" + ms(t));
    t = osGetTime();
    ctr::VolumeWriter again(ctr::card(), "/essai");
    copyTree(reader, {{"main", false, data.size()}}, again, err, b.app.progressFor("Essai"));
    say("         la meme copie avec l'avancement a l'ecran" + ms(t));
    t = osGetTime();
    for (int i = 0; i < 20; ++i) b.draw();
    say("         20 images" + ms(t));
    {
        constexpr u64 kId = 0x0004000000EF0100ULL;
        t = osGetTime();
        ctr::Volume v;
        v.openSave(MEDIATYPE_SD, kId);
        say("         ouvrir une save" + ms(t));
        t = osGetTime();
        v.removeContents("", err);
        say("         la vider" + ms(t));
        t = osGetTime();
        v.makeDir("/data");
        say("         creer un dossier" + ms(t));
        t = osGetTime();
        v.create("/data/slot1", 100000);
        say("         creer un fichier" + ms(t));
        t = osGetTime();
        Handle h = 0;
        v.open("/data/slot1", FS_OPEN_WRITE, h);
        say("         l'ouvrir" + ms(t));
        t = osGetTime();
        u32 done = 0;
        FSFILE_Write(h, &done, 0, data.data(), 65536, 0);
        FSFILE_Write(h, &done, 65536, data.data(), 100000 - 65536, 0);
        say("         ecrire 100 Ko" + ms(t));
        t = osGetTime();
        FSFILE_Flush(h);
        say("         vider le tampon" + ms(t));
        t = osGetTime();
        FSFILE_Close(h);
        say("         le fermer" + ms(t));
        t = osGetTime();
        v.commit();
        say("         valider" + ms(t));
        t = osGetTime();
        ctr::VolumeReader rd(v, "");
        std::vector<Entry> es;
        rd.list(es, err);
        say("         lister" + ms(t));
        t = osGetTime();
        hashTree(rd, es, d, err);
        say("         relire" + ms(t));
        t = osGetTime();
        u64 value = (static_cast<u64>(SECUREVALUE_SLOT_SD) << 32) | (kId & 0xFFFFFF00u);
        u8 existed = 0;
        FSUSER_ControlSecureSave(SECURESAVE_ACTION_DELETE, &value, sizeof(value), &existed, sizeof(existed));
        say("         valeur de securite" + ms(t));
        t = osGetTime();
        aptSetHomeAllowed(false);
        aptSetHomeAllowed(true);
        aptSetSleepAllowed(false);
        aptSetSleepAllowed(true);
        say("         menu HOME et veille" + ms(t));
        t = osGetTime();
        b.app.host().backend().listTitles("");
        say("         liste des jeux" + ms(t));
    }
    ctr::card().removeTree("/essai/vitesse");
    ctr::card().removeFile("/essai/main");
}

void testHttps() {
    say("HTTPS");
    http::Http1Client client(std::string("MistyFile/") + kCtrVersion, ctr::tlsConnect);
    for (int i = 0; i < 3; ++i) {
        http::Request req;
        req.method = "GET";
        req.url = "https://www.googleapis.com/discovery/v1/apis/drive/v3/rest";
        http::Response resp;
        std::string err;
        const u64 t = osGetTime();
        const bool ok = client.send(req, resp, err);
        check(ok && resp.status == 200 && resp.body.size() > 50000,
              (i == 0 ? "Google, premiere connexion : " : "Google, session reprise : ") + std::to_string(resp.body.size()) + " octets " + err + ms(t));
    }
    for (const char* bad : {"https://expired.badssl.com/", "https://wrong.host.badssl.com/", "https://self-signed.badssl.com/"}) {
        http::Request req;
        req.method = "GET";
        req.url = bad;
        http::Response resp;
        std::string err;
        const bool refused = !client.send(req, resp, err);
        check(refused && err.find("certificat") != std::string::npos, std::string("certificat refuse : ") + bad + " -> " + err);
    }
    {
        http::Request req;
        req.method = "GET";
        req.url = "https://introuvable.invalid/";
        http::Response resp;
        std::string err;
        const u64 t = osGetTime();
        check(!client.send(req, resp, err) && err.find("DNS") != std::string::npos, "nom introuvable : " + err + ms(t));
    }
    std::string err;
    u64 t = osGetTime();
    check(!net::TcpStream::connectTo("127.0.0.1", 9, err, 3000) && osGetTime() - t < 4500, "port ferme : " + err + ms(t));
    t = osGetTime();
    check(!net::TcpStream::connectTo("10.255.255.1", 9, err, 2000) && osGetTime() - t < 3500, "adresse muette : " + err + ms(t));
}

void testLocal(Bench& b, TestHost& host, ctr::CtrBackend& backend) {
    say("Reseau local");
    b.ui.select("local");
    b.press(compact::kA);
    b.pick("ip");
    check(b.until([&] { return b.app.connected() && b.app.model().online(); }, 60000), "PC associe " + b.app.connectError());
    b.tab(1);
    u64 t = osGetTime();
    check(b.until([&] { return b.has("add:3ds_0004000000ABCD00"); }), "jeu 3DS propose" + ms(t));
    std::string rows;
    for (const auto& r : b.ui.rows()) rows += "\n           " + r.id + " | " + r.label + " | " + r.sub;
    say("         lignes :" + rows);
    for (int i = 0; i < 20; ++i) b.frame();
    b.shot("ajouter");
    const std::string pc = ctr::readText("/essai/dossier_pc.txt");
    b.pick("add:3ds_0004000000ABCD00");
    check(b.ui.selected() == "pc", "nouveau jeu : choix du dossier");
    b.press(compact::kA);
    check(b.until([&] { return b.has("type") && !b.has("state"); }), "dossiers du PC");
    b.shot("dossiers");
    host.typed = pc + "\\aventure";
    b.pick("type");
    b.pick("ok");
    check(b.until([&] { return b.is("Aventure 3DS", model::Verdict::OnlySwitch); }), "jeu 3DS ajoute");
    for (int i = 0; i < 60; ++i) b.frame();
    b.shot("jeu");
    t = osGetTime();
    b.pick("smart");
    check(b.until([&] { return b.is("Aventure 3DS", model::Verdict::UpToDate); }, 60000), "save 3DS envoyee au PC" + ms(t));
    // Le PC change la save, puis la console la reçoit.
    ctr::writeText("/essai/ordre.txt", "write aventure/main 300000 z");
    b.until([&] { return !ctr::card().isFile("/essai/ordre.txt"); });
    b.pick("check");
    check(b.until([&] { return b.is("Aventure 3DS", model::Verdict::PcNewer); }), "save changee sur le PC");
    t = osGetTime();
    b.pick("fetch");
    b.shot("remplacer");
    b.press(compact::kA);
    check(b.until([&] { return b.is("Aventure 3DS", model::Verdict::UpToDate); }, 60000), "save du PC installee dans le jeu" + ms(t));
    if (const model::GameInfo* g = b.game("Aventure 3DS")) say("         " + g->lastMessage);
    {
        // Le même jeu en cartouche, mais sans cartouche : rien n'est lu ni écrit, surtout pas la
        // version installée. Puis un jeu qui n'est pas installé.
        agent::Location card;
        card.kind = agent::Location::Kind::Ctr;
        card.titleId = "0004000000ABCD00";
        agent::Location installed = card, missing = card;
        card.card = true;
        missing.titleId = "0004000000123400";
        bool absent = false;
        std::string why;
        check(host.cartridge().empty() && backend.isBusy(card) && !backend.isBusy(installed), "sans cartouche : le jeu attend la sienne");
        check(!backend.openRead(card, absent, why) && !absent && why == agent::busyText(card), "rien a lire : " + why);
        why.clear();
        check(!backend.openWrite(card, why) && why == agent::busyText(card), "rien a ecrire : " + why);
        why.clear();
        check(!backend.openRead(missing, absent, why) && !absent && why == tr("This game is not installed on this 3DS."), "jeu absent : " + why);
    }
    {
        ctr::Volume save;
        uint64_t size = 0;
        save.openSave(MEDIATYPE_SD, 0x0004000000ABCD00ULL);
        check(save.isFile("/main", &size) && size == 300000, "fichier de la save : " + std::to_string(size) + " octets");
    }
    {
        // Écriture qui se passe mal : la save d'avant revient, au complet.
        agent::Location game;
        game.kind = agent::Location::Kind::Ctr;
        game.titleId = "0004000000ABCD00";
        const std::string from = ctr::kTmpDir + "/essai";
        ctr::card().makeDirs(from);
        ctr::writeText(from + "/intrus", std::string(5000, 'i'));
        std::string note, why;
        const bool done = backend.install(game, from, Sha256::Digest{}, note, why);
        check(!done && why.find(tr("(original save data restored)")) != std::string::npos, "ecriture ratee : " + why);
        ctr::card().removeTree(from);
        ctr::Volume save;
        uint64_t size = 0;
        save.openSave(MEDIATYPE_SD, 0x0004000000ABCD00ULL);
        check(save.isFile("/main", &size) && size == 300000 && !save.isFile("/intrus"), "ecriture ratee : la save d'avant est revenue");
    }
    for (const char* size : {"10", "500000"}) {  // même trajet, presque vide puis plus gros : part du réseau
        ctr::writeText("/essai/ordre.txt", std::string("write aventure/main ") + size + " w");
        b.until([&] { return !ctr::card().isFile("/essai/ordre.txt"); });
        t = osGetTime();
        b.pick("check");
        b.until([&] { return b.is("Aventure 3DS", model::Verdict::PcNewer); });
        const std::string checked = ms(t);
        t = osGetTime();
        b.pick("fetch");
        b.press(compact::kA);
        b.until([&] { return b.is("Aventure 3DS", model::Verdict::UpToDate); }, 60000);
        say(std::string("         ") + size + " octets recus" + ms(t) + ", verification" + checked);
    }
    b.press(compact::kB);
    b.tab(1);
    b.until([&] { return b.has("add:nds_roms_nds_saves_Aventure_DS.sav"); });
    b.pick("add:nds_roms_nds_saves_Aventure_DS.sav");
    b.pick("pc");
    b.until([&] { return b.has("type") && !b.has("state"); });
    host.typed = pc + "\\Aventure DS.sav";
    b.pick("type");
    b.pick("ok");
    b.until([&] { return b.is("Aventure DS", model::Verdict::OnlySwitch); });
    b.pick("smart");
    check(b.until([&] { return b.is("Aventure DS", model::Verdict::UpToDate); }, 60000), "save DS envoyee au PC");
    ctr::writeText("/essai/ordre.txt", "write Aventure DS.sav 65536 q");
    b.until([&] { return !ctr::card().isFile("/essai/ordre.txt"); });
    b.pick("smart");
    b.until([&] { return b.game("Aventure DS")->pending == 0 && ctr::readText("/roms/nds/saves/Aventure DS.sav")[0] == 'q'; }, 60000);
    check(ctr::readText("/roms/nds/saves/Aventure DS.sav") == std::string(65536, 'q'), "save DS du PC installee");
    for (int i = 0; i < 60; ++i) b.frame();
    b.press(compact::kB);
    b.shot("jeux");

    const auto sets = backend.listBackups();
    check(sets.size() == 2, "copies de securite : " + std::to_string(sets.size()) + " jeux");
    for (const auto& set : sets) {
        std::string note, err;
        t = osGetTime();
        const bool ok = b.app.restoreBackup(set, set.copies.back(), note, err);
        say("         restauration" + ms(t));
        check(ok, "copie restauree : " + set.label + " " + set.copies.back() + " " + err);
    }
    uint64_t size = 0;
    {
        ctr::Volume save;
        save.openSave(MEDIATYPE_SD, 0x0004000000ABCD00ULL);
        check(save.isFile("/main", &size) && size == 90000 && save.isFile("/dossier/b", &size) && size == 10, "save 3DS d'origine retrouvee");
    }
    check(ctr::readText("/roms/nds/saves/Aventure DS.sav") == std::string(65536, 'n'), "save DS d'origine retrouvee");
    for (const char* lang : {"en", "fr"}) {
        b.app.setLanguage(lang);
        for (int tab = 0; tab < 4; ++tab) {
            b.tab(tab);
            for (int i = 0; i < 15; ++i) b.frame();
            for (const auto& r : b.ui.rows()) {
                if (b.ui.select(r.id)) b.frame();
            }
            b.shot(std::string("onglet") + std::to_string(tab) + "_" + lang);
        }
    }
    b.app.goHome();
    b.ui.redraw();
}

void testDrive(Bench& b) {
    say("Google Drive");
    b.frame();
    b.press(compact::kB);
    b.ui.select("cloud");
    b.frame();
    b.shot("accueil_fr");
    b.press(compact::kA);
    check(b.app.cloud(), "mode Google Drive");
    if (!b.app.drive().hasClient()) return say("  pas d'identifiant Google dans cette compilation");
    b.pick("signin");
    const u64 t = osGetTime();
    const bool got = b.until([&] { return b.app.drive().account().state == ui::GoogleAccount::State::Waiting; }, 40000);
    check(got, "Google donne un code de connexion" + ms(t) + " " + b.app.drive().account().error);
    b.shot("google_code");
    b.pick("cancel");
    for (int i = 0; i < 30; ++i) b.frame();
    b.app.goHome();
}

void run() {
    ctr::Services services;
    std::string err;
    i18n::setConsoleName("3DS");
    const bool ok = services.start(err);
    if (!ctr::card().isFile("/essai/dossier_pc.txt")) return;  // vraie console : rien n'est touché
    say(std::string("MistyFile 3DS ") + kCtrVersion + ", memoire libre " + std::to_string(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024) + " Ko");
    check(ok, "services " + err);
    ctr::card().makeDirs(ctr::kBackupDir);
    ctr::card().makeDirs(ctr::kTmpDir);
    ctr::CtrCanvas canvas;
    check(canvas.init(), "dessin");
    ctr::Network network;
    network.start();
    check(ctr::Network::connected(), "reseau");
    ctr::Titles titles;
    titles.start(services.language());
    ctr::CtrBackend backend(titles);
    TestHost host(backend, services.deviceName());
    testFiles(host);
    u64 t = osGetTime();
    const auto list = titles.list();
    say("Jeux 3DS : " + std::to_string(list.size()) + ms(t));
    for (const auto& title : list) say("         " + ctr::idToHex(title.id) + " " + title.name + (title.icon.empty() ? " (sans image)" : ""));

    compact::AppOptions options;
    options.version = kCtrVersion;
    options.ports = proto::Ports::fromBase(47860);
    options.switchPort = 0;
    options.http = std::make_shared<http::Http1Client>(std::string("MistyFile/") + kCtrVersion, ctr::tlsConnect);
    {
        compact::ConsoleApp app(host, options);
        check(app.start(), "app demarree");
        backend.setProgressHook([&app](const std::string& label) { return app.progressFor(label); });
        compact::Ui ui(app, canvas);
        Bench b{canvas, app, ui, 0, {}};
        host.onFrame = [&] { b.draw(); };
        for (int i = 0; i < 5; ++i) b.frame();
        b.shot("accueil");
        testLocal(b, host, backend);
        testSpeed(b);
        testHttps();
        testDrive(b);
        for (const auto& c : b.cut) say("  ne tient pas : " + c);
        check(b.cut.empty(), "tous les textes tiennent");
        host.onFrame = nullptr;
        backend.setProgressHook(nullptr);
    }
    say(g_failures == 0 ? "TOUT EST OK" : std::to_string(g_failures) + " ECHEC(S)");
}

}  // namespace

int main() {
    osSetSpeedupEnable(true);
    gfxInitDefault();
    try {
        run();
    } catch (const std::exception& e) {
        say(std::string("EXCEPTION ") + e.what());
    }
    ctr::tlsExit();
    if (!g_log.empty()) say("FIN");
    gfxExit();
    return 0;
}
