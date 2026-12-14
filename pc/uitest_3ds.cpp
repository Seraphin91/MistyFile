// App 3DS essayée sur le PC, sans console : les vrais écrans et la vraie logique (compact/),
// avec une fausse 3DS (FakeBackend), le vrai contrôleur du PC et un faux Google. Chaque page est
// dessinée par le processeur et enregistrée en PNG (les deux écrans l'un sous l'autre).
//
//   mistyfile-uitest-3ds <dossier de sortie>
//
// Relève aussi les textes qui sortent de l'écran ou qui ne tiennent pas, en anglais et en français.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <thread>

#include "console_app.hpp"
#include "control_server.hpp"
#include "controller.hpp"
#include "fake_backend.hpp"
#include "fake_google.hpp"
#include "fs_tree.hpp"
#include "i18n.hpp"
#include "pc_util.hpp"
#include "png.hpp"
#include "pc_link.hpp"
#include "png_write.hpp"
#include "ui.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "imstb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

using namespace sb;
namespace fs = std::filesystem;

namespace {

int g_failures = 0;
fs::path g_out;

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  OK     " : "  ECHEC  ") << what << std::endl;
    if (!ok) ++g_failures;
}

void writeFile(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// ================================================================= Dessin par le processeur

class SoftCanvas : public compact::Canvas {
public:
    // widen : largeur des lettres par rapport à la police du PC (celle de la 3DS est plus large).
    explicit SoftCanvas(const std::string& font, float widen) : data_(font), widen_(widen) {
        ok_ = !data_.empty() && stbtt_InitFont(&font_, reinterpret_cast<const unsigned char*>(data_.data()), 0) != 0;
        if (!ok_) return;
        int descent = 0, gap = 0;
        stbtt_GetFontVMetrics(&font_, &ascent_, &descent, &gap);
        height_ = ascent_ - descent;
        for (auto& s : pixels_) s.assign(400 * 240, 0);
    }
    bool ok() const { return ok_; }

    void begin(compact::Screen screen, compact::Color background) override {
        at_ = screen == compact::Screen::Top ? 0 : 1;
        width_ = at_ == 0 ? 400 : 320;
        std::fill(pixels_[at_].begin(), pixels_[at_].end(), background | 0xFF000000u);
    }
    void rect(float x, float y, float w, float h, compact::Color color) override {
        fill(x, y, w, h, color, [](float, float) { return 1.0f; });
    }
    void disc(float cx, float cy, float radius, compact::Color color) override {
        fill(cx - radius - 1, cy - radius - 1, 2 * radius + 2, 2 * radius + 2, color, [&](float px, float py) {
            return std::clamp(radius + 0.5f - std::hypot(px - cx, py - cy), 0.0f, 1.0f);
        });
    }
    void text(float x, float y, float size, compact::Color color, const std::string& text) override {
        const float w = textWidth(size, text);
        if (x < -0.5f || x + w > static_cast<float>(width_) + 0.5f || (at_ == 0 && (y < 0 || y + size > 240.5f))) {
            outside.insert(text);
        }
        shown.push_back(text);
        const float scale = size / static_cast<float>(height_);
        float pen = x;
        for (size_t i = 0; i < text.size();) {
            const int cp = next(text, i);
            int advance = 0, bearing = 0;
            stbtt_GetCodepointHMetrics(&font_, cp, &advance, &bearing);
            int x0, y0, x1, y1;
            stbtt_GetCodepointBitmapBox(&font_, cp, scale * widen_, scale, &x0, &y0, &x1, &y1);
            const int w1 = x1 - x0, h1 = y1 - y0;
            if (w1 > 0 && h1 > 0) {
                std::vector<unsigned char> mask(static_cast<size_t>(w1) * static_cast<size_t>(h1));
                stbtt_MakeCodepointBitmap(&font_, mask.data(), w1, h1, w1, scale * widen_, scale, cp);
                const int left = static_cast<int>(std::lround(pen)) + x0;
                const int top = static_cast<int>(std::lround(y + static_cast<float>(ascent_) * scale)) + y0;
                for (int gy = 0; gy < h1; ++gy) {
                    for (int gx = 0; gx < w1; ++gx) {
                        blend(left + gx, top + gy, color, static_cast<float>(mask[static_cast<size_t>(gy * w1 + gx)]) / 255.0f);
                    }
                }
            }
            pen += static_cast<float>(advance) * scale * widen_;
        }
    }
    float textWidth(float size, const std::string& text) override {
        float w = 0.0f;
        for (size_t i = 0; i < text.size();) {
            int advance = 0, bearing = 0;
            stbtt_GetCodepointHMetrics(&font_, next(text, i), &advance, &bearing);
            w += static_cast<float>(advance);
        }
        return w * size / static_cast<float>(height_) * widen_;
    }
    void image(int id, float x, float y, float w, float h) override {
        const auto it = images_.find(id);
        if (it == images_.end()) {
            check(false, "image inconnue dessinee : " + std::to_string(id));
            return;
        }
        const ui::IconImage& im = it->second;
        for (int py = 0; py < static_cast<int>(h); ++py) {
            for (int px = 0; px < static_cast<int>(w); ++px) {
                const int sx = std::min(im.width - 1, px * im.width / static_cast<int>(w));
                const int sy = std::min(im.height - 1, py * im.height / static_cast<int>(h));
                const uint8_t* p = &im.rgba[static_cast<size_t>(sy * im.width + sx) * 4];
                blend(static_cast<int>(x) + px, static_cast<int>(y) + py, compact::rgb(p[0], p[1], p[2]), static_cast<float>(p[3]) / 255.0f);
            }
        }
    }
    int createImage(int w, int h, const uint8_t* rgba) override {
        check(w > 0 && h > 0 && w <= 128 && h <= 128, "image de 128 x 128 au plus (" + std::to_string(w) + " x " + std::to_string(h) + ")");
        ui::IconImage im;
        im.width = w;
        im.height = h;
        im.rgba.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        images_[++lastId_] = std::move(im);
        return lastId_;
    }
    void destroyImage(int id) override { images_.erase(id); }
    size_t imageCount() const { return images_.size(); }

    // Les deux écrans l'un sous l'autre, agrandis deux fois.
    void save(const std::string& name) {
        constexpr int k = 2, w = 400 * k, h = 484 * k;
        std::vector<uint32_t> out(static_cast<size_t>(w) * static_cast<size_t>(h), 0xFF101010u);
        for (int s = 0; s < 2; ++s) {
            const int sw = s == 0 ? 400 : 320, ox = (400 - sw) / 2 * k, oy = s * 244 * k;
            for (int y = 0; y < 240 * k; ++y) {
                for (int x = 0; x < sw * k; ++x) {
                    out[static_cast<size_t>((oy + y) * w + ox + x)] = pixels_[s][static_cast<size_t>(y / k * 400 + x / k)];
                }
            }
        }
        std::string err;
        check(ui::writePng(pc::pathToUtf8(g_out / (name + ".png")), out.data(), w, h, w, err), "capture " + name + " " + err);
    }

    std::set<std::string> outside;
    std::vector<std::string> shown;  // textes dessinés depuis le dernier clear()

protected:
    void corner(float x, float y, float r, int quarter, compact::Color color) override {
        const float cx = quarter % 2 == 0 ? x + r : x, cy = quarter < 2 ? y + r : y;
        fill(x, y, r, r, color, [&](float px, float py) {
            return std::clamp(r + 0.5f - std::hypot(px - cx, py - cy), 0.0f, 1.0f);
        });
    }

private:
    template <class Cover>
    void fill(float x, float y, float w, float h, compact::Color color, Cover cover) {
        for (int py = static_cast<int>(std::floor(y)); py < static_cast<int>(std::ceil(y + h)); ++py) {
            for (int px = static_cast<int>(std::floor(x)); px < static_cast<int>(std::ceil(x + w)); ++px) {
                const float cx = static_cast<float>(px) + 0.5f, cy = static_cast<float>(py) + 0.5f;
                if (cx < x || cx > x + w || cy < y || cy > y + h) continue;
                blend(px, py, color, cover(cx, cy));
            }
        }
    }
    void blend(int x, int y, compact::Color color, float alpha) {
        if (x < 0 || y < 0 || x >= width_ || y >= 240 || alpha <= 0.0f) return;
        alpha *= static_cast<float>(color >> 24) / 255.0f;
        uint32_t& d = pixels_[at_][static_cast<size_t>(y * 400 + x)];
        uint32_t out = 0xFF000000u;
        for (int shift = 0; shift < 24; shift += 8) {
            const float a = static_cast<float>((d >> shift) & 255), b = static_cast<float>((color >> shift) & 255);
            out |= static_cast<uint32_t>(std::lround(a + (b - a) * alpha)) << shift;
        }
        d = out;
    }
    static int next(const std::string& s, size_t& i) {
        const unsigned char c = static_cast<unsigned char>(s[i++]);
        int cp = c, more = 0;
        if (c >= 0xF0) cp = c & 7, more = 3;
        else if (c >= 0xE0) cp = c & 15, more = 2;
        else if (c >= 0xC0) cp = c & 31, more = 1;
        while (more-- > 0 && i < s.size()) cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 63);
        return cp;
    }

    std::string data_;
    float widen_ = 1.0f;
    stbtt_fontinfo font_{};
    bool ok_ = false;
    int ascent_ = 0, height_ = 1, width_ = 400;
    size_t at_ = 0;
    std::vector<uint32_t> pixels_[2];
    std::map<int, ui::IconImage> images_;
    int lastId_ = 0;
};

// ================================================================= Fausse console

// Image de jeu 48 x 48, comme celle que l'app 3DS tire d'un jeu : dégradé et disque.
std::string iconPng(uint8_t r, uint8_t g, uint8_t b) {
    std::vector<uint8_t> rgba(48 * 48 * 4, 255);
    for (int y = 0; y < 48; ++y) {
        for (int x = 0; x < 48; ++x) {
            uint8_t* p = &rgba[static_cast<size_t>(y * 48 + x) * 4];
            const bool disc = std::hypot(x - 28.0, y - 20.0) < 11.0;
            p[0] = disc ? 255 : static_cast<uint8_t>(r * (60 + x) / 108);
            p[1] = disc ? 236 : static_cast<uint8_t>(g * (60 + y) / 108);
            p[2] = disc ? 170 : b;
        }
    }
    std::string out;
    png::encode(48, 48, rgba.data(), out);
    return out;
}

class TestHost : public compact::Host {
public:
    explicit TestHost(pc::FakeBackend& backend, std::string name) : backend_(backend), name_(std::move(name)) {}
    agent::Backend& backend() override { return backend_; }
    std::string deviceName() override { return name_; }
    std::string loadText(const std::string& name) override {
        const auto it = files.find(name);
        return it == files.end() ? std::string() : it->second;
    }
    bool saveText(const std::string& name, const std::string& text) override {
        files[name] = text;
        return true;
    }
    bool removeFile(const std::string& name) override { return files.erase(name) > 0; }
    std::vector<std::string> broadcastTargets() override { return {"127.0.0.1"}; }
    bool askIp(const std::string&, std::string& out) override {
        prompt(tr("PC IP address (shown in the PC app's settings)"), tr("e.g. 192.168.1.20"));
        out = "127.0.0.1";
        return true;
    }
    bool askCode(const std::string& header, const std::string&, std::string& out) override {
        prompt(header, tr("The code is shown in the MistyFile app on the PC."));
        headers.push_back(header);
        out = codeSource ? codeSource() : std::string();
        if (headers.size() == 1 && !out.empty()) out[0] = static_cast<char>('0' + (out[0] - '0' + 1) % 10);  // faute de frappe
        return true;
    }
    bool keyboard(const std::string& title, const std::string& initial, std::string& out) override {
        prompt(title, initial);
        titles.push_back(title);
        out = typed.empty() ? initial : typed;
        return true;
    }
    void renderFrame() override {
        ++progressFrames;
        if (onFrame) onFrame();
    }
    void setKeepAwake(bool on) override { awake = on; }
    void setBackupsToKeep(int n) override { backupsToKeep = n; }
    void setGameBackups(const std::map<std::string, int>& byLocation) override { gameBackups = byLocation; }
    std::string tempDir() override {
        fs::create_directories(backend_.root() / "tmp");
        return pc::pathToUtf8(backend_.root() / "tmp");
    }
    bool deviceSecret(std::string& out) override {
        out = "secret-de-" + name_;
        return true;
    }
    std::vector<BackupSet> listBackups() override { return backups; }
    bool restoreBackup(const BackupSet& set, const std::string& copy, std::string&, std::string& err) override {
        restored = set.label + " " + copy;
        if (restoreFails) err = "SD card error";
        return !restoreFails;
    }
    std::vector<std::string> ndsFolders() override { return {"sdmc:/roms/nds/saves"}; }
    std::string cartridge() override { return ndsCard ? "nds" : backend_.cartridge(); }
    bool gameIcon(const agent::Location& loc, ui::IconImage& out) override {
        std::string data, err;
        if (loc.kind != agent::Location::Kind::Ctr || !backend_.readIcon("title", loc.titleId, data, err)) return false;
        return png::decode(data, 1024, out.width, out.height, out.rgba);
    }

    std::map<std::string, std::string> files;
    std::map<std::string, int> gameBackups;
    std::vector<std::string> headers, titles;
    std::function<std::string()> codeSource;
    std::function<void()> onFrame;
    std::function<void(const std::string& title, const std::string& text)> prompt;  // écran pendant la saisie
    std::string typed, restored;
    std::vector<BackupSet> backups;
    bool awake = false, restoreFails = false, ndsCard = false;
    int progressFrames = 0, backupsToKeep = -1;

private:
    pc::FakeBackend& backend_;
    std::string name_;
};

// Une console complète : app, écrans, et de quoi les piloter.
class Device {
public:
    Device(const fs::path& root, const std::string& name, SoftCanvas& canvas, const compact::AppOptions& options)
        : backend(root, Console::N3ds), host(backend, name), canvas_(canvas), options_(options) {
        host.onFrame = [this] { ui->draw(); };
        host.prompt = [this](const std::string& title, const std::string& text) {
            ui->drawPrompt(title, text);
            canvas_.save("saisie_" + std::to_string(prompts++ % 4));
        };
        launch();
    }
    void launch() {
        ui.reset();
        app.reset();
        app = std::make_unique<compact::ConsoleApp>(host, options_);
        started = app->start();
        ui = std::make_unique<compact::Ui>(*app, canvas_);
    }
    void frame(uint32_t down = 0) {
        compact::Input in;
        in.down = in.held = down;
        in.seconds = seconds += 1.0 / 60.0;
        frame(in);
    }
    void frame(const compact::Input& in) {
        app->update();
        ui->update(in);
        if (!ui->needsDraw()) return;
        ++drawn;
        canvas_.shown.clear();
        ui->draw();
        if (ui->overflowed()) overflowed.insert(std::string(i18n::language()) + " | " + ui->title() + " | " + ui->selected());
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) frame();
    }
    void press(uint32_t button) {
        frame(button);
        frames(3);
    }
    void tap(float x, float y) {
        compact::Input in;
        in.touching = true;
        in.x = x;
        in.y = y;
        in.seconds = seconds += 1.0 / 60.0;
        frame(in);
        frames(3);
    }
    // Ligne de ce nom choisie, puis A.
    bool pick(const std::string& id) {
        if (!ui->select(id)) {
            std::cout << "         lignes :";
            for (const auto& r : ui->rows()) std::cout << " [" << r.id << "]";
            std::cout << std::endl;
            return false;
        }
        press(compact::kA);
        return true;
    }
    bool has(const std::string& id) const {
        for (const auto& r : ui->rows()) {
            if (r.id == id) return true;
        }
        return false;
    }
    std::string value(const std::string& id) const {
        for (const auto& r : ui->rows()) {
            if (r.id == id) return r.value.empty() ? r.sub : r.value;
        }
        return "(pas de ligne " + id + ")";
    }
    bool until(const std::function<bool()>& done, int ms = 10000) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end) {
            frame();
            if (done()) {
                frames(2);
                return true;
            }
            sleepMs(2);
        }
        return false;
    }
    // Un texte est-il à l'écran (dernier dessin) ?
    bool sees(const std::string& part) {
        ui->redraw();
        frame();
        std::string all;
        for (const auto& t : canvas_.shown) all += t + " ";
        return all.find(part) != std::string::npos;
    }
    // Jeu 3DS de la liste : celui de la cartouche, ou celui qui est installé.
    const model::GameInfo* version(const std::string& titleId, bool card) {
        for (const auto& g : app->model().games()) {
            if (g.titleId == titleId && g.card == card) return &g;
        }
        return nullptr;
    }
    model::Verdict verdictOf(const std::string& titleId, bool card) {
        const model::GameInfo* g = version(titleId, card);
        return g && g->pending == 0 ? g->verdict : model::Verdict::Unknown;
    }
    int rowAt(const std::string& id) const {  // place dans la page (-1 : absente)
        const auto rows = ui->rows();
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].id == id) return static_cast<int>(i);
        }
        return -1;
    }
    bool enabled(const std::string& id) const {
        const int at = rowAt(id);
        return at >= 0 && ui->rows()[static_cast<size_t>(at)].enabled;
    }
    const model::GameInfo* game(const std::string& name) {
        for (const auto& g : app->model().games()) {
            if (g.name == name) return &g;
        }
        return nullptr;
    }
    model::Verdict verdict(const std::string& name) {
        const model::GameInfo* g = game(name);
        return g && g->pending == 0 ? g->verdict : model::Verdict::Unknown;
    }
    void roots(int tab) { tap(40.0f + 80.0f * static_cast<float>(tab), 225.0f); }  // onglets

    pc::FakeBackend backend;
    TestHost host;
    std::unique_ptr<compact::ConsoleApp> app;
    std::unique_ptr<compact::Ui> ui;
    bool started = false;
    double seconds = 0;
    int drawn = 0, prompts = 0;
    std::set<std::string> overflowed;

private:
    SoftCanvas& canvas_;
    compact::AppOptions options_;
};

const std::string kAventure = "0004000000ABCD00", kCourse = "0004000000EF0100";

void makeConsole(const fs::path& root) {
    writeFile(root / "3ds" / kAventure / "name.txt", "Aventure 3DS");
    writeFile(root / "3ds" / kAventure / "icon.jpg", iconPng(220, 90, 40));
    writeFile(root / "3ds" / kAventure / "save" / "main", std::string(90000, 'm'));
    writeFile(root / "3ds" / kCourse / "name.txt", "Les Aventuriers de la Grande Course Fantastique 2 - Édition Deluxe");
    writeFile(root / "3ds" / kCourse / "save" / "data" / "slot1", std::string(2000, 'c'));
    writeFile(root / "sd" / "roms" / "nds" / "saves" / "Aventure DS.sav", std::string(65536, 'n'));
    writeFile(root / "sd" / "roms" / "nds" / "saves" / "Puzzle DS (Europe) (En,Fr,De,Es,It).sav", std::string(8192, 'p'));
    writeFile(root / "sd" / "roms" / "nds" / "saves" / "notes.txt", "pas une save");
}

// Pages d'un mode, dans les deux langues : captures, et relevé des textes qui ne tiennent pas.
void languages(Device& d, SoftCanvas& canvas, const std::string& prefix, const std::string gameId) {
    for (const char* lang : {"en", "fr"}) {
        d.app->setLanguage(lang);
        d.frames(3);
        const std::string end = std::string("_") + lang;
        d.roots(0);
        canvas.save(prefix + "_jeux" + end);
        // Chaque ligne de chaque page passe à l'écran : un texte trop long serait relevé.
        const auto walk = [&] {
            for (const auto& r : d.ui->rows()) {
                if (d.ui->select(r.id)) d.frame();
            }
        };
        walk();
        check(d.pick("game:" + gameId), prefix + " : page d'un jeu" + end);
        canvas.save(prefix + "_jeu" + end);
        walk();
        canvas.save(prefix + "_jeu_bas" + end);
        if (d.ui->select("keep")) {
            d.press(compact::kA);
            walk();
            canvas.save(prefix + "_copies" + end);
            d.press(compact::kB);
        }
        if (d.ui->select("send")) {
            d.press(compact::kA);
            if (d.ui->dialogOpen()) {
                canvas.save(prefix + "_confirmer" + end);
                d.press(compact::kB);
            }
        }
        if (d.ui->select("remove")) {
            d.press(compact::kA);
            check(d.ui->dialogOpen(), prefix + " : confirmation avant de retirer un jeu" + end);
            canvas.save(prefix + "_retirer" + end);
            d.press(compact::kB);
            check(!d.ui->dialogOpen() && d.app->model().find(gameId), prefix + " : B annule, le jeu reste" + end);
        }
        d.press(compact::kB);
        d.roots(1);
        d.until([&] { return !d.has("loading"); });
        walk();
        d.ui->select("add:3ds_" + kAventure);
        d.frames(10);
        canvas.save(prefix + "_ajouter" + end);
        d.roots(2);
        walk();
        canvas.save(prefix + "_liaison" + end);
        d.roots(3);
        walk();
        d.ui->select("backups");
        d.frame();
        canvas.save(prefix + "_plus" + end);
        check(d.pick("settings"), prefix + " : parametres" + end);
        canvas.save(prefix + "_parametres" + end);
        walk();
        check(d.pick("lang"), prefix + " : choix de la langue" + end);
        canvas.save(prefix + "_langue" + end);
        d.press(compact::kB);
        d.press(compact::kB);
        check(d.pick("backups"), prefix + " : copies de securite" + end);
        walk();
        canvas.save(prefix + "_sauvegardes" + end);
        if (d.has("b:aventure")) {
            d.pick("b:aventure");
            walk();
            canvas.save(prefix + "_restaurer" + end);
            d.press(compact::kA);
            canvas.save(prefix + "_restaurer_confirmer" + end);
            d.press(compact::kB);
            d.press(compact::kB);
        }
        d.press(compact::kB);
        check(d.pick("log"), prefix + " : journal" + end);
        walk();
        canvas.save(prefix + "_journal" + end);
        d.press(compact::kB);
    }
    d.app->setLanguage("en");
    d.frames(3);
}

// ================================================================= Mode réseau local

void runLocal(const fs::path& work, SoftCanvas& canvas) {
    std::cout << "App 3DS : reseau local" << std::endl;
    const fs::path root = work / "local";
    makeConsole(root / "console");
    writeFile(root / "pc" / "ds" / "autre.sav", std::string(512, 'a'));
    writeFile(root / "pc" / "ds" / "lisez.txt", "texte");
    writeFile(root / "data" / "config.ini", "[app]\npc_name=Mon PC\n");

    pc::Controller controller;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.console = Console::N3ds;
    co.ports = proto::Ports::fromBase(47890);
    co.dataDir = root / "data";
    std::string err;
    check(controller.start(co, err), "partie 3DS du PC demarree " + err);
    auto server = std::make_unique<pc::ControlServer>();
    check(server->start(controller, "127.0.0.1", co.ports.control, "Mon PC", err), "serveur de controle " + err);
    std::atomic<bool> stop{false};
    std::thread ticker([&] {
        const i18n::ConsoleScope scope(consoleName(Console::N3ds));
        while (!stop) {
            controller.tick();
            sleepMs(3);
        }
    });

    compact::AppOptions options;
    options.ports = co.ports;
    options.switchPort = 0;
    options.version = "1.1.0";
    options.retryMs = 300;
    Device d(root / "console", "3DS de test", canvas, options);
    d.host.codeSource = [&] {
        const auto r = controller.pendingPairing();
        return r ? r->code : std::string();
    };
    d.host.backups = {{"aventure", "Aventure 3DS", {}, {"2026-12-13_21-14-05", "2026-12-10_08-00-00"}}};
    d.host.backups[0].loc.kind = agent::Location::Kind::Ctr;
    d.host.backups[0].loc.titleId = kAventure;

    check(d.started, "app 3DS demarree");
    d.frames(4);
    check(d.app->view() == compact::ConsoleApp::View::Home && !d.app->connecting(), "accueil : rien ne se connecte avant le choix");
    canvas.save("accueil_en");
    {
        const int before = d.drawn;
        d.frames(50);
        check(d.drawn == before, "rien n'est redessine quand rien ne change");
    }
    check(d.ui->selected() == "local", "accueil : premier lancement sur « Reseau local »");
    d.press(compact::kA);
    check(d.app->view() == compact::ConsoleApp::View::Local && d.has("ip"), "reseau local sans PC connu : page de connexion");
    canvas.save("local_premier_en");
    check(d.pick("ip"), "adresse du PC demandee");
    check(d.until([&] { return d.app->connected() && d.app->model().online(); }, 15000),
          "PC associe par code, connexion chiffree " + d.app->connectError());
    check(d.host.headers.size() == 2, "faute de frappe : le code est redemande");
    check(d.host.awake && d.host.files.count("pcs.txt") && d.host.files.count("device_id.txt"),
          "PC associe garde sur la carte SD, veille retenue");

    // --- Ajouter un jeu 3DS
    d.roots(0);
    check(d.has("none") && d.has("add"), "liste vide : proposition d'ajouter un jeu");
    canvas.save("local_vide_en");
    d.pick("add");
    check(d.until([&] { return d.has("add:3ds_" + kAventure); }), "jeux 3DS de la console proposes");
    check(d.has("add:3ds_" + kCourse) && d.has("add:nds_roms_nds_saves_Aventure_DS.sav"), "fichiers .sav proposes dans la meme liste");
    d.ui->select("add:3ds_" + kAventure);
    d.frames(10);
    canvas.save("local_ajouter_en");
    d.pick("add:3ds_" + kAventure);
    check(d.has("pc") && d.ui->selected() == "pc" && !d.has("loading"), "nouveau jeu : choix du dossier du PC");
    canvas.save("local_nouveau_en");
    d.press(compact::kA);
    check(d.until([&] { return d.has("type") && !d.has("state"); }), "dossiers du PC : emplacements");
    canvas.save("local_dossiers_en");
    d.host.typed = pc::pathToUtf8(root / "pc" / "3ds" / "aventure");
    d.pick("type");
    check(d.value("pc") == d.host.typed && d.ui->selected() == "ok", "chemin tape au clavier (" + d.value("pc") + ")");
    canvas.save("local_nouveau_pret_en");
    d.press(compact::kA);
    check(d.until([&] { return d.game("Aventure 3DS") && d.ui->title() == "Aventure 3DS"; }), "jeu ajoute, sa page s'ouvre");
    check(d.until([&] { return d.verdict("Aventure 3DS") == model::Verdict::OnlySwitch; }), "save seulement sur la console");
    check(d.until([&] { return d.game("Aventure 3DS")->iconVersion != 0; }), "image du jeu recue du PC");
    d.frames(20);
    canvas.save("local_jeu_nouveau_en");

    // --- Synchroniser dans les deux sens
    d.pick("smart");
    check(d.until([&] { return d.verdict("Aventure 3DS") == model::Verdict::UpToDate; }), "synchronise vers le PC");
    check(readFile(root / "pc" / "3ds" / "aventure" / "main") == std::string(90000, 'm'), "save sur le PC identique");
    check(d.host.progressFrames > 0, "avancement dessine pendant la copie (" + std::to_string(d.host.progressFrames) + ")");
    writeFile(root / "pc" / "3ds" / "aventure" / "main", std::string(50000, 'z'));
    d.pick("check");
    check(d.until([&] { return d.verdict("Aventure 3DS") == model::Verdict::PcNewer; }), "save changee sur le PC : a recevoir");
    d.pick("fetch");
    check(d.ui->dialogOpen(), "remplacer la save : confirmation");
    canvas.save("local_recevoir_en");
    d.press(compact::kA);
    check(d.until([&] { return d.verdict("Aventure 3DS") == model::Verdict::UpToDate; }) &&
              readFile(root / "console" / "3ds" / kAventure / "save" / "main") == std::string(50000, 'z'),
          "save du PC installee sur la console");

    // --- Jeu DS : un fichier .sav
    d.press(compact::kB);
    d.roots(1);
    check(d.until([&] { return d.has("add:nds_roms_nds_saves_Aventure_DS.sav"); }), "liste des jeux relue");
    check(d.value("add:3ds_" + kAventure) == "Already in the list", "jeu deja dans la liste signale");
    d.pick("add:nds_roms_nds_saves_Aventure_DS.sav");
    d.press(compact::kA);
    check(d.until([&] { return d.has("type") && !d.has("state"); }), "jeu DS : dossiers du PC");
    d.host.typed = pc::pathToUtf8(root / "pc" / "ds" / "Aventure DS.sav");
    d.pick("type");
    d.pick("ok");
    check(d.until([&] { return d.verdict("Aventure DS") == model::Verdict::OnlySwitch; }), "jeu DS ajoute");
    d.pick("smart");
    check(d.until([&] { return d.verdict("Aventure DS") == model::Verdict::UpToDate; }) &&
              readFile(root / "pc" / "ds" / "Aventure DS.sav") == std::string(65536, 'n'),
          "jeu DS : fichier .sav sur le PC");
    d.pick("pc");
    check(d.until([&] { return d.has("f:autre.sav"); }) && !d.has("f:lisez.txt"), "dossier du PC : seuls les .sav sont proposes");
    check(d.has("use") && d.has("f:Aventure DS.sav"), "dossier du PC : fichier du meme nom que le jeu propose");
    canvas.save("local_dossier_sav_en");
    d.press(compact::kB);
    d.pick("file");
    check(d.until([&] { return d.has("f:Aventure DS.sav"); }) && !d.has("f:notes.txt"), "carte SD : fichiers .sav seulement");
    canvas.save("local_carte_sd_en");
    d.pick("up");
    check(d.until([&] { return d.has("d:saves"); }), "carte SD : dossier parent");
    d.press(compact::kB);

    // --- Réglages, copies par jeu, restauration
    d.pick("keep");
    d.pick("o:3");
    check(d.until([&] { return d.host.gameBackups["nds_roms_nds_saves_Aventure_DS.sav"] == 3; }), "copies propres a un jeu transmises a la console");
    d.press(compact::kB);
    d.roots(3);
    d.pick("settings");
    d.pick("keep");
    d.pick("o:4");
    check(d.host.backupsToKeep == 10 && d.host.files["settings.txt"].find("backups_keep=10") != std::string::npos, "copies a garder sur la console");
    d.press(compact::kB);
    d.pick("backups");
    d.pick("b:aventure");
    d.pick("c:2026-12-10_08-00-00");
    check(d.ui->dialogOpen(), "restaurer : confirmation, curseur sur Annuler");
    d.press(compact::kA);
    check(d.host.restored.empty(), "restaurer : A sur Annuler ne fait rien");
    d.press(compact::kA);
    d.press(compact::kUp);
    d.press(compact::kA);
    check(d.host.restored == "Aventure 3DS 2026-12-10_08-00-00" && d.ui->title() == "Backup restored", "copie restauree (" + d.host.restored + ")");
    d.press(compact::kA);
    d.press(compact::kB);

    // --- Boutons, stylet
    d.roots(0);
    d.press(compact::kR);
    check(d.has("browse") || d.has("loading"), "R : onglet suivant");
    d.press(compact::kL);
    check(d.has("all:smart"), "L : onglet precedent");
    d.ui->select("all:smart");
    d.press(compact::kDown);
    check(d.ui->selected().rfind("game:", 0) == 0, "bas : ligne suivante");
    d.press(compact::kUp);
    d.press(compact::kUp);
    check(d.ui->selected() == "all:fetch", "haut sur la premiere ligne : va a la derniere");
    {
        // Glissement au stylet : la liste défile et rien n'est choisi.
        d.ui->select("all:smart");
        d.frame();
        compact::Input in;
        in.touching = true;
        in.x = 100;
        for (int i = 0; i < 12; ++i) {
            in.y = 180.0f - static_cast<float>(i) * 10.0f;
            in.seconds = d.seconds += 0.016;
            d.frame(in);
        }
        d.frames(3);
        check(!d.ui->dialogOpen() && d.has("all:smart") && d.ui->selected() == "all:smart", "glisser au stylet : defilement seulement");
        canvas.save("local_defilement_en");
    }

    languages(d, canvas, "local", d.game("Aventure 3DS")->id);

    // --- PC éteint : dernier état connu, puis reconnexion toute seule
    server->stop();
    check(d.until([&] { return !d.app->connected(); }, 15000), "PC ferme : coupure vue");
    d.roots(0);
    check(d.app->model().games().size() == 2 && !d.app->model().offlineSince().empty(), "hors ligne : jeux toujours affiches");
    canvas.save("local_hors_ligne_en");
    d.app->setLanguage("fr");
    d.roots(2);
    d.until([&] { return d.app->retryIn() >= 0 && !d.app->connectError().empty(); }, 8000);
    canvas.save("local_pc_absent_fr");
    d.app->setLanguage("en");
    server = std::make_unique<pc::ControlServer>();
    check(server->start(controller, "127.0.0.1", co.ports.control, "Mon PC", err), "PC rouvert " + err);
    check(d.until([&] { return d.app->connected() && d.app->model().online(); }, 20000), "reconnexion toute seule, sans code");
    check(d.host.headers.size() == 2, "aucun nouveau code demande");

    // --- Retour à l'accueil, relance
    d.until([&] { return !d.app->copying(); });  // vérification faite à la connexion
    d.press(compact::kB);
    check(d.app->view() == compact::ConsoleApp::View::Home && !d.app->connected() && !d.host.awake, "B : accueil, connexion fermee");
    d.launch();
    d.frames(3);
    check(d.app->local().games().size() == 2, "relance : dernier etat relu sur la carte SD");
    d.press(compact::kA);
    check(d.until([&] { return d.app->connected(); }, 10000), "relance : PC associe retrouve");
    // Vérification automatique après la connexion : tant qu'elle dure, un jeu ne peut pas être retiré.
    int calm = 0;
    d.until([&] {
        const model::GameInfo* g = d.game("Aventure DS");
        const bool idle = d.app->model().online() && !d.app->copying() && g && g->pending == 0 && g->pcKnown && g->swKnown;
        calm = idle ? calm + 1 : 0;
        return calm > 100;
    });
    d.roots(0);
    d.pick("game:" + d.game("Aventure DS")->id);
    d.pick("remove");
    check(d.ui->dialogOpen(), "retirer un jeu : confirmation demandee");
    d.press(compact::kUp);
    d.press(compact::kA);
    check(d.until([&] { return d.app->model().games().size() == 1 && d.has("all:smart"); }), "jeu retire de la liste");
    check(fs::exists(root / "pc" / "ds" / "Aventure DS.sav"), "jeu retire : sa save reste sur le PC");
    d.press(compact::kStart);
    check(d.ui->quitRequested(), "START : quitter");
    for (const auto& t : d.overflowed) std::cout << "  ne tient pas : " << t << std::endl;
    check(d.overflowed.empty(), "tous les textes tiennent (reseau local)");
    d.ui.reset();
    d.app.reset();
    stop = true;
    ticker.join();
    server->stop();
    controller.stop();
}

// ================================================================= Cartouche et jeu installé

// Cartouche d'un jeu dans la fausse 3DS : insérée, ou retirée.
void insertCard(const fs::path& root, const std::string& id, bool in) {
    std::error_code ec;
    if (in) fs::remove(root / "card" / id / "absent", ec);
    else writeFile(root / "card" / id / "absent", "");
}

// Le même jeu en cartouche et installé : deux saves, jamais mélangées. Les deux cartouches sont retirées.
void makeCards(const fs::path& root) {
    makeConsole(root);
    writeFile(root / "card" / kAventure / "name.txt", "Aventure 3DS");
    writeFile(root / "card" / kAventure / "save" / "main", std::string(40000, 'k'));
    writeFile(root / "card" / kCourse / "name.txt", "Course 3DS");
    writeFile(root / "card" / kCourse / "save" / "data" / "slot1", std::string(3000, 'r'));
    insertCard(root, kAventure, false);
    insertCard(root, kCourse, false);
}

void runCards(const fs::path& work, SoftCanvas& canvas) {
    std::cout << "App 3DS : cartouches" << std::endl;
    using model::SyncMode;
    using model::Verdict;
    const fs::path root = work / "cards", console = root / "console";
    const std::string cardRow = "add:3ds_" + kAventure + "_card", digitalRow = "add:3ds_" + kAventure;
    const fs::path cardSave = console / "card" / kAventure / "save" / "main";
    const fs::path digitalSave = console / "3ds" / kAventure / "save" / "main";
    makeCards(console);
    writeFile(root / "data" / "config.ini", "[app]\npc_name=Mon PC\n");
    pc::Controller controller;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.console = Console::N3ds;
    co.ports = proto::Ports::fromBase(47895);
    co.dataDir = root / "data";
    std::string err;
    pc::ControlServer server;
    check(controller.start(co, err) && server.start(controller, "127.0.0.1", co.ports.control, "Mon PC", err), "PC demarre " + err);
    std::atomic<bool> stop{false};
    std::thread ticker([&] {
        const i18n::ConsoleScope scope(consoleName(Console::N3ds));
        while (!stop) {
            controller.tick();
            sleepMs(3);
        }
    });
    compact::AppOptions options;
    options.ports = co.ports;
    options.switchPort = 0;
    options.version = "1.1.0";
    Device d(console, "3DS de test", canvas, options);
    d.host.codeSource = [&] {
        const auto r = controller.pendingPairing();
        return r ? r->code : std::string();
    };
    d.frames(4);
    d.press(compact::kA);
    d.pick("ip");
    check(d.until([&] { return d.app->connected() && d.app->model().online(); }, 15000), "PC associe");

    // --- Page « Ajouter » : la cartouche en haut, ou « Vide »
    d.roots(1);
    check(d.until([&] { return d.has(digitalRow); }) && d.has("nocard") && !d.has(cardRow), "lecteur vide : « Vide », puis les jeux installes");
    check(d.rowAt("nocard") < d.rowAt(digitalRow), "« Vide » est en haut");
    canvas.save("cartouche_vide_en");
    d.host.ndsCard = true;
    check(d.until([&] { return d.sees("DS cartridge"); }), "cartouche DS : pas encore prise en charge, c'est dit");
    d.host.ndsCard = false;
    insertCard(console, kAventure, true);
    check(d.until([&] { return d.has(cardRow); }), "cartouche inseree : elle apparait toute seule");
    check(d.has(digitalRow) && d.rowAt(cardRow) < d.rowAt(digitalRow) && !d.has("nocard"), "la cartouche en haut, le meme jeu installe en dessous");
    d.ui->select(cardRow);
    d.frames(20);
    canvas.save("cartouche_ajouter_en");

    // --- Les deux versions dans la liste, chacune son dossier
    const auto add = [&](const std::string& row, const fs::path& dir) {
        d.roots(1);
        d.until([&] { return d.has(row); });
        d.pick(row);
        if (row == cardRow) canvas.save("cartouche_nouveau_en");
        d.press(compact::kA);
        d.until([&] { return d.has("type") && !d.has("state"); });
        d.host.typed = pc::pathToUtf8(dir);
        d.pick("type");
        d.press(compact::kA);
    };
    const fs::path cardPc = root / "pc" / "cartouche", digitalPc = root / "pc" / "installe";
    add(cardRow, cardPc);
    check(d.until([&] { return d.verdictOf(kAventure, true) == Verdict::OnlySwitch; }), "jeu en cartouche ajoute");
    check(d.value("media") == "Cartridge", "page du jeu : cartouche (" + d.value("media") + ")");
    d.press(compact::kB);
    d.roots(1);
    check(d.until([&] { return d.has(digitalRow); }) && d.value(cardRow) == "Already in the list" && d.value(digitalRow) != "Already in the list",
          "cartouche deja dans la liste, la version installee non");
    add(digitalRow, digitalPc);
    check(d.until([&] { return d.verdictOf(kAventure, false) == Verdict::OnlySwitch; }) && d.app->model().games().size() == 2,
          "le meme jeu installe, ajoute a part");
    d.press(compact::kB);
    d.roots(0);
    const std::string cardId = d.version(kAventure, true)->id, digitalId = d.version(kAventure, false)->id;
    d.pick("all:smart");
    check(d.until([&] { return d.verdictOf(kAventure, true) == Verdict::UpToDate && d.verdictOf(kAventure, false) == Verdict::UpToDate; }) &&
              readFile(cardPc / "main") == std::string(40000, 'k') && readFile(digitalPc / "main") == std::string(90000, 'm'),
          "tout synchroniser : chaque version dans son dossier du PC");
    check(d.value("game:" + cardId).rfind("Cartridge", 0) == 0 && d.value("game:" + digitalId).rfind("Digital", 0) == 0,
          "liste : « " + d.value("game:" + cardId) + " » et « " + d.value("game:" + digitalId) + " »");
    d.until([&] { return d.version(kAventure, true)->iconVersion != 0; });
    d.ui->select("game:" + cardId);
    d.frames(20);
    canvas.save("cartouche_jeux_en");

    // --- Du PC vers la cartouche : la version installée ne bouge pas
    writeFile(cardPc / "main", std::string(40000, 'K'));
    d.pick("game:" + cardId);
    d.pick("check");
    check(d.until([&] { return d.verdictOf(kAventure, true) == Verdict::PcNewer; }), "save de la cartouche changee sur le PC");
    d.pick("smart");
    check(d.until([&] { return d.verdictOf(kAventure, true) == Verdict::UpToDate; }) && readFile(cardSave) == std::string(40000, 'K') &&
              readFile(digitalSave) == std::string(90000, 'm'),
          "save ecrite dans la cartouche, celle du jeu installe intacte");

    // --- Cartouche retirée : le jeu reste dans la liste, aucune copie possible
    writeFile(cardPc / "main", std::string(40000, 'X'));
    insertCard(console, kAventure, false);
    check(d.until([&] { return d.verdictOf(kAventure, true) == Verdict::Busy; }), "cartouche retiree : vu tout seul");
    check(d.sees("Insert the cartridge") && !d.enabled("smart") && !d.enabled("send") && !d.enabled("fetch"),
          "« Inserez la cartouche », copies impossibles");
    check(d.verdictOf(kAventure, false) == Verdict::UpToDate, "la version installee reste a jour");
    canvas.save("cartouche_absente_en");
    d.app->setLanguage("fr");
    d.frames(5);
    canvas.save("cartouche_absente_fr");
    d.press(compact::kB);
    d.frames(5);
    canvas.save("cartouche_jeux_fr");
    d.roots(1);
    d.until([&] { return d.has(digitalRow) && !d.has(cardRow); });
    canvas.save("cartouche_vide_fr");
    insertCard(console, kCourse, true);
    d.until([&] { return d.has("add:3ds_" + kCourse + "_card"); });
    d.ui->select("add:3ds_" + kCourse + "_card");
    d.frames(20);
    canvas.save("cartouche_ajouter_fr");
    d.app->setLanguage("en");
    d.roots(0);
    check(d.verdictOf(kAventure, true) == Verdict::Busy, "une autre cartouche ne compte pas");
    for (const SyncMode mode : {SyncMode::Push, SyncMode::Pull, SyncMode::Smart}) d.app->model().sync(cardId, mode);
    d.until([&] { return d.version(kAventure, true)->pending > 0; }, 2000);
    d.until([&] { return d.version(kAventure, true)->pending == 0 && !d.app->copying(); });
    check(readFile(cardSave) == std::string(40000, 'K') && readFile(digitalSave) == std::string(90000, 'm') &&
              readFile(cardPc / "main") == std::string(40000, 'X') &&
              readFile(console / "card" / kCourse / "save" / "data" / "slot1") == std::string(3000, 'r'),
          "copies forcees sans la cartouche : rien n'est ecrit nulle part");
    writeFile(digitalPc / "main", std::string(90000, 'M'));
    d.app->model().check(digitalId);
    check(d.until([&] { return d.verdictOf(kAventure, false) == Verdict::PcNewer; }), "save du jeu installe changee sur le PC");
    d.pick("all:smart");
    check(d.until([&] { return d.verdictOf(kAventure, false) == Verdict::UpToDate; }) && readFile(digitalSave) == std::string(90000, 'M') &&
              d.verdictOf(kAventure, true) == Verdict::Busy,
          "tout synchroniser sans la cartouche : les autres jeux passent");

    // --- Cartouche remise : son état revient tout seul, puis la copie
    insertCard(console, kCourse, false);
    insertCard(console, kAventure, true);
    check(d.until([&] { return d.verdictOf(kAventure, true) == Verdict::PcNewer; }), "cartouche remise : son etat revient tout seul");
    d.pick("game:" + cardId);
    d.pick("smart");
    check(d.until([&] { return d.verdictOf(kAventure, true) == Verdict::UpToDate; }) && readFile(cardSave) == std::string(40000, 'X'),
          "copie vers la cartouche remise");
    for (const auto& t : d.overflowed) std::cout << "  ne tient pas : " << t << std::endl;
    check(d.overflowed.empty(), "tous les textes tiennent (cartouches)");
    d.ui.reset();
    d.app.reset();
    stop = true;
    ticker.join();
    server.stop();
    controller.stop();
    pc::Config saved;
    check(saved.load(co.dataDir / "config.ini", err) && saved.games.size() == 2 && saved.games[0].loc.card && !saved.games[1].loc.card &&
              saved.games[0].loc.titleId == saved.games[1].loc.titleId,
          "les deux versions relues dans les reglages du PC " + err);

    // --- Google Drive : un dossier par version
    auto google = std::make_shared<pc::testing::FakeGoogle>();
    google->pendingPolls = 1000000;
    compact::AppOptions cloudOptions;
    cloudOptions.version = "1.1.0";
    cloudOptions.http = google;
    cloudOptions.googleClient = pc::testing::kTestClient;
    Device c(console, "3DS de test", canvas, cloudOptions);
    const auto calm = [&] {
        int quiet = 0;
        return c.until([&] {
            bool busy = c.app->drive().active();
            for (const auto& g : c.app->drive().games()) busy = busy || g.pending > 0;
            quiet = busy ? 0 : quiet + 1;
            return quiet > 5;
        }, 30000);
    };
    c.frames(3);
    c.press(compact::kLeft);
    c.press(compact::kA);
    c.pick("signin");
    c.until([&] { return c.app->drive().account().state == ui::GoogleAccount::State::Waiting; });
    google->approveNow();
    check(c.until([&] { return c.app->drive().online(); }, 15000) && calm(), "Google Drive : connecte");
    for (const std::string& row : {cardRow, digitalRow}) {
        c.roots(1);
        c.until([&] { return c.has(row); });
        c.pick(row);
        calm();
        c.press(compact::kB);
    }
    c.roots(0);
    c.pick("all:smart");
    check(calm() && c.verdictOf(kAventure, true) == Verdict::UpToDate && c.verdictOf(kAventure, false) == Verdict::UpToDate,
          "Google Drive : les deux versions envoyees");
    {
        std::set<std::string> folders;
        for (const auto& [id, f] : google->files) {
            if (f.mime == pc::testing::kFolderMime && !f.trashed) folders.insert(f.name);
        }
        check(folders.count("Aventure 3DS") && folders.count("Aventure 3DS (cartridge)"), "Google Drive : un dossier par version");
        check(google->count("save") == 2, "Google Drive : deux saves");
    }
    insertCard(console, kAventure, false);
    check(c.until([&] { return c.verdictOf(kAventure, true) == Verdict::Busy; }), "Google Drive : cartouche retiree, vu tout seul");
    c.frames(20);
    canvas.save("cartouche_drive_en");
    writeFile(digitalSave, std::string(90000, 'n'));
    c.pick("all:smart");
    check(calm() && c.verdictOf(kAventure, false) == Verdict::UpToDate && c.verdictOf(kAventure, true) == Verdict::Busy,
          "Google Drive : tout synchroniser sans la cartouche");
    insertCard(console, kAventure, true);
    check(c.until([&] { return c.verdictOf(kAventure, true) == Verdict::UpToDate; }) && readFile(cardSave) == std::string(40000, 'X'),
          "Google Drive : cartouche remise, toujours a jour");
    check(c.overflowed.empty(), "tous les textes tiennent (cartouches, Google Drive)");
}

// ================================================================= Pourquoi le PC ne répond pas

void runLink() {
    std::cout << "App 3DS : raisons d'un echec de connexion" << std::endl;
    remote::link::Snapshot snap;
    snap.me = secure::Identity{secure::newId(), "3DS de test"};
    snap.options.ports = proto::Ports::fromBase(47880);
    snap.options.explain = true;
    snap.options.connectTimeoutMs = 3000;
    snap.options.discoveryMs = 300;
    snap.broadcast = {"127.0.0.1"};
    remote::link::Plan plan;
    plan.ips = {"127.0.0.1"};
    plan.discover = plan.allowPairing = plan.manual = true;
    auto out = remote::link::attempt(plan, snap);
    check(out.kind == remote::link::Outcome::Kind::Failed && out.error.find("MistyFile is not open") != std::string::npos,
          "PC trouve, MistyFile ferme (" + out.error + ")");
    std::string err;
    {
        // Le PC répond à la recherche, mais la connexion ne passe pas (pare-feu, par exemple).
        std::atomic<bool> stop{false};
        std::thread responder([&] {
            std::string ignored;
            net::runDiscoveryResponder("127.0.0.1", snap.options.ports.discovery, proto::kDiscoveryRequest,
                                       [] { return std::string(proto::kDiscoveryReplyPrefix) + "Mon PC"; }, stop, ignored);
        });
        sleepMs(200);
        snap.options.discoveryMs = 1500;
        out = remote::link::attempt(plan, snap);
        check(out.error.find("does not go through") != std::string::npos, "PC trouve par la recherche, connexion bloquee (" + out.error + ")");
        snap.options.discoveryMs = 300;
        stop = true;
        responder.join();
    }
    net::TcpServer old;  // app PC 1.0.0 : seulement la partie Switch
    check(old.listen("127.0.0.1", 47885, err), "fausse app PC 1.0.0 " + err);
    snap.options.switchPort = 47885;
    out = remote::link::attempt(plan, snap);
    check(out.error.find("does not handle the 3DS") != std::string::npos, "app PC trop ancienne : c'est dit (" + out.error + ")");
    snap.options.explain = false;
    out = remote::link::attempt(plan, snap);
    check(out.error == "The PC at 127.0.0.1 is not responding. Is the PC app open?", "app Switch : son message n'a pas change");
}

// ================================================================= Mode Google Drive

void runCloud(const fs::path& work, SoftCanvas& canvas) {
    std::cout << "App 3DS : Google Drive" << std::endl;
    const fs::path root = work / "cloud";
    makeConsole(root / "a");
    auto google = std::make_shared<pc::testing::FakeGoogle>();
    google->pendingPolls = 1000000;
    compact::AppOptions options;
    options.version = "1.1.0";
    options.http = google;
    options.googleClient = pc::testing::kTestClient;

    Device d(root / "a", "3DS de test", canvas, options);
    const auto calm = [](Device& x) {
        int quiet = 0;
        return x.until([&] {
            bool busy = x.app->drive().active();
            for (const auto& g : x.app->drive().games()) busy = busy || g.pending > 0;
            quiet = busy ? 0 : quiet + 1;
            return quiet > 5;
        }, 30000);
    };
    d.frames(3);
    d.press(compact::kLeft);
    check(d.ui->selected() == "cloud", "accueil : gauche va sur Google Drive");
    canvas.save("accueil_drive_en");
    d.press(compact::kA);
    check(d.app->cloud() && d.has("signin"), "Google Drive sans compte : page de connexion");
    canvas.save("drive_compte_en");
    d.pick("signin");
    check(d.until([&] { return d.app->drive().account().state == ui::GoogleAccount::State::Waiting; }), "code de Google affiche");
    check(d.sees(d.app->drive().account().userCode), "code a l'ecran");
    canvas.save("drive_code_en");
    i18n::setLanguage("fr");
    d.frames(80);
    canvas.save("drive_code_fr");
    i18n::setLanguage("en");
    google->approveNow();
    check(d.until([&] { return d.app->drive().online(); }, 15000), "connecte au compte Google");
    check(calm(d), "Drive lu");
    canvas.save("drive_connecte_en");

    d.roots(1);
    check(d.until([&] { return d.has("add:3ds_" + kAventure); }), "jeux de la console proposes");
    d.pick("add:3ds_" + kAventure);
    check(d.until([&] { return d.ui->title() == "Aventure 3DS"; }), "jeu 3DS ajoute sans rien demander d'autre");
    calm(d);
    d.pick("smart");
    check(calm(d) && d.verdict("Aventure 3DS") == model::Verdict::UpToDate, "save 3DS envoyee sur Google Drive");
    d.press(compact::kB);
    d.roots(1);
    d.until([&] { return d.has("add:nds_roms_nds_saves_Aventure_DS.sav"); });
    d.pick("add:nds_roms_nds_saves_Aventure_DS.sav");
    d.until([&] { return d.ui->title() == "Aventure DS"; });
    calm(d);
    d.pick("smart");
    check(calm(d) && d.verdict("Aventure DS") == model::Verdict::UpToDate, "save DS envoyee sur Google Drive");
    d.press(compact::kB);
    {
        std::set<std::string> folders;
        for (const auto& [id, f] : google->files) {
            if (f.mime == pc::testing::kFolderMime && !f.trashed) folders.insert(f.name);
        }
        check(folders.count("3ds") && folders.count("nds") && !folders.count("switch"), "dossiers 3ds et nds sur le Drive, pas de dossier switch");
    }
    check(google->count("icon") == 1, "image du jeu 3DS envoyee (" + std::to_string(google->count("icon")) + ")");
    d.frames(30);
    canvas.save("drive_jeux_en");

    // --- Une deuxième 3DS : les jeux arrivent, s'ajoutent, et les saves aussi
    makeConsole(root / "b");
    writeFile(root / "b" / "3ds" / kAventure / "save" / "main", std::string(10, 'v'));
    std::error_code ec;
    fs::remove(root / "b" / "sd" / "roms" / "nds" / "saves" / "Aventure DS.sav", ec);
    Device e(root / "b", "Autre 3DS", canvas, options);
    e.frames(2);
    e.press(compact::kLeft);
    e.press(compact::kA);
    e.pick("signin");
    e.until([&] { return e.app->drive().account().state == ui::GoogleAccount::State::Waiting; });
    google->approveNow();
    check(e.until([&] { return e.app->drive().online(); }, 15000) && calm(e), "deuxieme 3DS : meme compte");
    e.roots(0);
    check(e.game("Aventure 3DS") && e.game("Aventure 3DS")->driveOnly && e.game("Aventure DS"), "deuxieme 3DS : jeux vus sur le Drive");
    canvas.save("drive_autre_console_en");
    e.pick("game:" + e.game("Aventure DS")->id);
    canvas.save("drive_seulement_en");
    check(e.pick("add"), "jeu du Drive ajoute a cette console");
    calm(e);
    e.pick("smart");
    check(calm(e) && readFile(root / "b" / "sd" / "roms" / "nds" / "saves" / "Aventure DS.sav") == std::string(65536, 'n'),
          "save DS recue sur la deuxieme 3DS");
    e.press(compact::kB);
    e.pick("game:" + e.game("Aventure 3DS")->id);
    e.pick("add");
    calm(e);
    check(e.verdict("Aventure 3DS") == model::Verdict::Conflict, "save differente des deux cotes : conflit, rien d'ecrase");
    canvas.save("drive_conflit_en");
    e.pick("fetch");
    e.press(compact::kA);
    check(calm(e) && readFile(root / "b" / "3ds" / kAventure / "save" / "main") == std::string(90000, 'm'), "conflit : version du Drive choisie");

    d.ui->select("all:check");
    languages(d, canvas, "drive", d.game("Aventure 3DS")->id);
    check(calm(d), "au repos");

    // --- Réglage du Drive, quitter pendant une copie, déconnexion
    d.roots(3);
    d.pick("settings");
    d.pick("drivekeep");
    d.pick("o:1");
    calm(d);
    check(d.app->model().settings().driveBackups == 1, "anciennes versions gardees sur le Drive : reglage partage");
    d.press(compact::kB);
    writeFile(root / "a" / "3ds" / kAventure / "save" / "main", std::string(6 * 1024 * 1024, 'q'));
    d.roots(0);
    d.press(compact::kY);
    calm(d);
    d.press(compact::kX);
    if (d.app->copying()) {
        d.press(compact::kStart);
        check(d.ui->dialogOpen() && !d.ui->quitRequested(), "START pendant une copie : confirmation");
        canvas.save("drive_quitter_en");
        d.press(compact::kB);
    }
    check(calm(d) && d.verdict("Aventure 3DS") == model::Verdict::UpToDate, "copie terminee");
    d.roots(2);
    d.pick("signout");
    d.press(compact::kUp);
    d.press(compact::kA);
    calm(d);
    check(!d.app->drive().online() && d.has("signin"), "deconnexion de Google");
    d.press(compact::kB);
    check(d.app->view() == compact::ConsoleApp::View::Home, "B : accueil");
    for (Device* x : {&d, &e}) {
        for (const auto& t : x->overflowed) std::cout << "  ne tient pas : " << t << std::endl;
        check(x->overflowed.empty(), "tous les textes tiennent (Google Drive)");
    }
}

// ================================================================= PC pour l'essai dans un émulateur

// Vrai côté PC pour MistyFileTest.3dsx (3ds/test) : <sd> est la carte SD de l'émulateur. Le code
// d'association y est déposé, et les ordres du test (« write fichier taille lettre ») y sont lus.
int serve(const fs::path& sd, const fs::path& work) {
    const fs::path desk = sd / "essai", files = work / "pc";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(files);
    writeFile(work / "data" / "config.ini", "[app]\npc_name=Mon PC\n");
    writeFile(desk / "dossier_pc.txt", pc::pathToUtf8(fs::absolute(files)));
    pc::Controller controller;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.console = Console::N3ds;
    co.ports = proto::Ports::fromBase(47860);
    co.dataDir = work / "data";
    std::string err;
    pc::ControlServer server;
    if (!controller.start(co, err) || !server.start(controller, "127.0.0.1", co.ports.control, "Mon PC", err)) {
        std::cout << "Serveur impossible : " << err << std::endl;
        return 1;
    }
    std::cout << "Serveur pret" << std::endl;
    const i18n::ConsoleScope scope(consoleName(Console::N3ds));
    const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(10);
    while (std::chrono::steady_clock::now() < end && !fs::exists(desk / "fini.txt", ec)) {
        controller.tick();
        if (const auto r = controller.pendingPairing()) {
            if (readFile(desk / "code.txt") != r->code) writeFile(desk / "code.txt", r->code);
        }
        const std::string order = readFile(desk / "ordre.txt");
        if (order.compare(0, 6, "write ") == 0) {
            const size_t b = order.find_last_of(' '), a = order.find_last_of(' ', b - 1);
            writeFile(files / pc::pathFromUtf8(order.substr(6, a - 6)),
                      std::string(static_cast<size_t>(std::stoul(order.substr(a + 1, b - a - 1))), order[b + 1]));
            fs::remove(desk / "ordre.txt", ec);
        }
        sleepMs(5);
    }
    server.stop();
    controller.stop();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    pc::setupConsole();
    const auto args = pc::utf8Args(argc, argv);
    if (args.size() < 2) {
        std::cout << "Usage : mistyfile-uitest-3ds <dossier de sortie>" << std::endl;
        return 2;
    }
    if (args[1] == "--serve" && args.size() == 4) {
        std::string err;
        net::init(err);
        return serve(pc::pathFromUtf8(args[2]), pc::pathFromUtf8(args[3]));
    }
    g_out = pc::normalizeDir(pc::pathFromUtf8(args[1]));
    std::error_code ec;
    fs::remove_all(g_out, ec);
    fs::create_directories(g_out);
    std::string err;
    net::init(err);
    i18n::setConsoleName("3DS");
    SoftCanvas canvas(readFile(args.size() > 2 ? pc::pathFromUtf8(args[2]) : fs::path("C:/Windows/Fonts/segoeui.ttf")), 1.08f);
    check(canvas.ok(), "police");
    if (canvas.ok()) {
        runLink();
        runLocal(g_out / "work", canvas);
        runCards(g_out / "work", canvas);
        runCloud(g_out / "work", canvas);
    }
    for (const auto& t : canvas.outside) std::cout << "  hors de l'ecran : " << t << std::endl;
    check(canvas.outside.empty(), "aucun texte hors de l'ecran");
    check(canvas.imageCount() == 0, "images toutes rendues (" + std::to_string(canvas.imageCount()) + ")");
    net::cleanup();
    std::cout << std::endl << (g_failures == 0 ? "TOUT EST OK" : std::to_string(g_failures) + " ECHEC(S)") << std::endl;
    return g_failures == 0 ? 0 : 1;
}
