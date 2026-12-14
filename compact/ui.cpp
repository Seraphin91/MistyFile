// Écrans des petites consoles : navigation (boutons et stylet), mise en page et dessin.
// Le contenu des pages est dans ui_pages.cpp.

#include "ui.hpp"

#include <algorithm>
#include <cmath>

#include "i18n.hpp"
#include "logo_rgba.inc"
#include "png.hpp"
#include "texts.hpp"
#include "theme.hpp"

namespace sb::compact {

using namespace theme;
using model::GameInfo;
using model::SyncMode;
using model::Verdict;
using ui::GoogleAccount;

namespace {

// Écran du haut : en-tête, contenu, barre d'avancement (pendant une copie), boutons.
constexpr float kHeaderH = 26.0f;
constexpr float kHintsH = 22.0f;
constexpr float kProgressH = 34.0f;
// Écran du bas : titre, lignes, onglets.
constexpr float kTitleH = 28.0f;
constexpr float kTabsH = 30.0f;
constexpr float kRowX = 6.0f;
constexpr float kRowW = 302.0f;
constexpr float kPad = 8.0f;
constexpr float kLabelSize = 15.0f;
constexpr float kValueSize = 13.0f;
constexpr float kSubSize = 12.0f;
constexpr float kIcon = 34.0f;
constexpr float kMinText = 10.0f;
constexpr float kDialogButtonH = 44.0f, kDialogGap = 8.0f;

constexpr double kRepeatDelay = 0.38, kRepeatEvery = 0.085;
constexpr size_t kMaxImages = 64;
constexpr int kImageSize = 64;
constexpr uint32_t kDirections = kUp | kDown | kLeft | kRight;

float lineHeight(float size) { return std::ceil(size * 1.12f); }
float count(size_t n) { return static_cast<float>(n); }

// Fin du caractère UTF-8 qui commence à i.
size_t nextChar(const std::string& s, size_t i) {
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    return i;
}

bool validImage(const ui::IconImage& i) {
    return i.width > 0 && i.height > 0 && i.width <= 512 && i.height <= 512 &&
           i.rgba.size() == static_cast<size_t>(i.width) * static_cast<size_t>(i.height) * 4;
}

std::string modeName(ConsoleApp::View view) {
    return view == ConsoleApp::View::Cloud ? std::string("Google Drive") : std::string(tr("Local network"));
}

}  // namespace

// ================================================================= Mise en place

Ui::Ui(ConsoleApp& app, Canvas& canvas) : app_(app), canvas_(canvas) {
    ui::textView().console = true;
    ui::textView().compact = true;
    logoSmall_ = canvas_.createImage(kLogoSmallSize, kLogoSmallSize, kLogoSmall);
    ui::IconImage large;
    large.width = large.height = kLogoLargeSize;
    large.rgba.assign(kLogoLarge, kLogoLarge + sizeof(kLogoLarge));
    png::shrink(large.width, large.height, large.rgba, 96);
    logoLarge_ = canvas_.createImage(large.width, large.height, large.rgba.data());
    root(Kind::Home);
}

Ui::~Ui() {
    for (auto& [key, t] : images_) {
        if (t.id >= 0) canvas_.destroyImage(t.id);
    }
    if (logoSmall_ >= 0) canvas_.destroyImage(logoSmall_);
    if (logoLarge_ >= 0) canvas_.destroyImage(logoLarge_);
}

void Ui::message(const std::string& title, const std::string& text) {
    Dialog d;
    d.title = title;
    d.text = text;
    d.buttons.push_back({"OK", false, true, nullptr});
    ask(std::move(d));
    dirty_ = true;
}

void Ui::confirm(const std::string& title, const std::string& text, const std::string& yes, std::function<void()> fn,
                 bool danger) {
    Dialog d;
    d.title = title;
    d.text = text;
    d.buttons.push_back({yes, danger, !danger, std::move(fn)});
    d.buttons.push_back({tr("Cancel"), false, false, nullptr});
    d.focus = danger ? 1 : 0;  // choix risqué : le curseur part sur « Annuler »
    ask(std::move(d));
}

// ================================================================= Navigation

const std::array<Ui::Kind, 4>& Ui::tabOrder() {
    static const std::array<Kind, 4> order = {Kind::Games, Kind::Add, Kind::Link, Kind::More};
    return order;
}

void Ui::root(Kind kind) {
    if (!stack_.empty()) tabs_[stack_.front().kind] = stack_.front();
    stack_.clear();
    Page p;
    const auto it = tabs_.find(kind);
    if (it != tabs_.end()) p = it->second;
    p.kind = kind;
    p.follow = true;
    switch (kind) {
        case Kind::Games: p.title = tr("Games"); break;
        case Kind::Add: p.title = tr("Add a game"); break;
        case Kind::Link: p.title = app_.cloud() ? tr("Google account") : tr("PC connection"); break;
        case Kind::More: p.title = tr("More"); break;
        default: p.title = "MistyFile"; break;
    }
    stack_.push_back(std::move(p));
    rebuild_ = true;
    if (kind == Kind::Add) loadCandidates();
}

void Ui::push(Page p) {
    stack_.push_back(std::move(p));
    rebuild_ = true;
}

void Ui::pop() {
    if (stack_.size() > 1) stack_.pop_back();
    page().follow = true;
    rebuild_ = true;
}

void Ui::back() {
    if (!atRoot()) return pop();
    if (page().kind == Kind::Home) return;
    leaveMode();
}

void Ui::enterMode(ConsoleApp::View mode) {
    app_.choose(mode);
    ui::textView().cloud = mode == ConsoleApp::View::Cloud;
    tabs_.clear();
    stack_.clear();
    scan_ = Scan::None;
    candidates_.clear();
    // Pas encore de compte ni de PC : on commence par la connexion.
    const bool setup = mode == ConsoleApp::View::Cloud ? !app_.drive().online() : !app_.knownPc();
    root(setup ? Kind::Link : Kind::Games);
}

void Ui::leaveMode() {
    const auto go = [this] {
        app_.goHome();
        tabs_.clear();
        stack_.clear();
        root(Kind::Home);
        page().selected = app_.lastMode() == ConsoleApp::View::Cloud ? "cloud" : "local";
    };
    if (app_.copying()) {
        confirm(tr("Back to the home screen?"),
                tr("A copy is in progress. If you leave, it is cancelled and the save data is not damaged."),
                tr("Back to home"), go, true);
        return;
    }
    go();
}

void Ui::requestQuit() {
    if (!app_.copying()) {
        quit_ = true;
        return;
    }
    confirm(tr("Quit now?"), tr("A copy is in progress. If you quit, it is cancelled and the save data is not damaged."),
            tr("Quit"), [this] { quit_ = true; }, true);
}

void Ui::tab(int step) {
    if (!atRoot() || page().kind == Kind::Home) return;
    const auto& order = tabOrder();
    const int at = static_cast<int>(std::find(order.begin(), order.end(), page().kind) - order.begin());
    root(order[static_cast<size_t>((at + step + 4) % 4)]);
}

Ui::Page* Ui::findPage(uint64_t token) {
    for (auto& p : stack_) {
        if (p.token == token && token != 0) return &p;
    }
    return nullptr;
}

// Deux affichages avant l'action : l'annonce (« Chargement… ») est bien à l'écran.
void Ui::later(std::function<void()> fn) { later_.emplace_back(2, std::move(fn)); }

int Ui::indexOf(const std::string& id) const {
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].id == id && !rows_[i].heading) return static_cast<int>(i);
    }
    return -1;
}

void Ui::moveCursor(int step, bool wrapAround) {
    const int n = static_cast<int>(rows_.size());
    int i = indexOf(page().selected);
    for (int tries = 0; tries < n; ++tries) {
        i += step > 0 ? 1 : -1;
        if (i < 0 || i >= n) {
            if (!wrapAround) return;
            i = i < 0 ? n - 1 : 0;
        }
        if (rows_[static_cast<size_t>(i)].heading) continue;
        page().selected = rows_[static_cast<size_t>(i)].id;
        page().follow = true;
        dirty_ = true;
        return;
    }
}

void Ui::activate(int index) {
    if (index < 0 || index >= static_cast<int>(rows_.size())) return;
    const Row& r = rows_[static_cast<size_t>(index)];
    if (r.heading) return;
    page().selected = r.id;
    page().follow = true;
    dirty_ = true;
    if (!r.enabled || !r.pick) return;
    const auto pick = r.pick;  // la page peut changer pendant l'action
    rebuild_ = true;
    pick();
}

float Ui::viewTop() const { return kTitleH; }
float Ui::viewBottom() const {
    return atRoot() && page().kind != Kind::Home ? kScreenHeight - kTabsH : kScreenHeight;
}

// Stylet : un appui bref choisit, un glissement fait défiler.
void Ui::touched(const Input& in) {
    const bool list = dialogs_.empty() && page().kind != Kind::Home;
    if (in.touching && !touching_) {
        touching_ = true;
        dragging_ = false;
        touchX_ = touchLastX_ = in.x;
        touchY_ = touchLastY_ = in.y;
        touchScroll_ = page().scroll;
        pressed_.clear();
        if (list && in.y >= viewTop() && in.y < viewBottom()) {
            const float y = in.y - viewTop() + page().scroll;
            for (const auto& r : rows_) {
                if (!r.heading && y >= r.y && y < r.y + r.h) pressed_ = r.id;
            }
        }
        if (!pressed_.empty()) dirty_ = true;
        return;
    }
    if (in.touching) {
        touchLastX_ = in.x;
        touchLastY_ = in.y;
        if (!dragging_ && list && touchY_ >= viewTop() && touchY_ < viewBottom() && std::fabs(in.y - touchY_) > 7.0f) {
            dragging_ = true;
            pressed_.clear();
        }
        if (!dragging_) return;
        const float most = std::max(0.0f, contentH_ - (viewBottom() - viewTop()));
        const float to = std::clamp(touchScroll_ + touchY_ - in.y, 0.0f, most);
        if (to == page().scroll) return;
        page().scroll = to;
        page().follow = false;
        dirty_ = true;
        return;
    }
    if (!touching_) return;
    touching_ = false;
    pressed_.clear();
    dirty_ = true;
    if (!dragging_) tap(touchLastX_, touchLastY_);
    dragging_ = false;
}

float Ui::dialogTop() const {
    const float n = count(dialogs_.front().buttons.size());
    const float total = n * (kDialogButtonH + kDialogGap) - kDialogGap;
    return kTitleH + (kScreenHeight - kTitleH - total) * 0.5f;
}

void Ui::answer(size_t button) {
    const auto pick = dialogs_.front().buttons[button].pick;
    dialogs_.erase(dialogs_.begin());
    rebuild_ = true;
    if (pick) pick();
}

void Ui::tap(float x, float y) {
    if (!dialogs_.empty()) {
        const size_t n = dialogs_.front().buttons.size();
        for (size_t i = 0; i < n; ++i) {
            const float top = dialogTop() + count(i) * (kDialogButtonH + kDialogGap);
            if (y >= top && y < top + kDialogButtonH && x >= 16.0f && x < kBottomWidth - 16.0f) return answer(i);
        }
        return;
    }
    if (page().kind == Kind::Home) {
        if (y >= 16.0f && y <= 192.0f) activate(x < kBottomWidth * 0.5f ? 0 : 1);
        return;
    }
    if (y < viewTop()) {
        if (x < 60.0f && !atRoot()) back();
        return;
    }
    if (y >= viewBottom()) {
        const Kind kind = tabOrder()[static_cast<size_t>(std::clamp(static_cast<int>(x / (kBottomWidth / 4)), 0, 3))];
        if (kind != page().kind) root(kind);
        return;
    }
    const float at = y - viewTop() + page().scroll;
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (at >= rows_[i].y && at < rows_[i].y + rows_[i].h) return activate(static_cast<int>(i));
    }
}

void Ui::buttons(uint32_t down, bool fresh) {
    if (down & kStart) {
        requestQuit();
        dirty_ = true;
        return;
    }
    if (!dialogs_.empty()) {
        Dialog& d = dialogs_.front();
        const int n = static_cast<int>(d.buttons.size());
        const int step = (down & (kUp | kLeft)) ? -1 : (down & (kDown | kRight)) ? 1 : 0;
        if (step != 0) {
            d.focus = std::clamp(d.focus + step, 0, n - 1);
            dirty_ = true;
        }
        if (down & kA) answer(static_cast<size_t>(d.focus));
        else if (down & kB) answer(static_cast<size_t>(n - 1));
        return;
    }
    if (down & kB) return back();
    if (down & kL) return tab(-1);
    if (down & kR) return tab(1);
    const bool home = page().kind == Kind::Home;
    if ((down & (kX | kY)) && atRoot() && page().kind == Kind::Games) {
        if (!app_.model().online() || app_.model().games().empty()) return;
        rebuild_ = true;
        if (down & kX) askSyncAll(SyncMode::Smart);
        else app_.model().checkAll();
        return;
    }
    if (down & kUp) moveCursor(-1, fresh && !home);
    if (down & kDown) moveCursor(1, fresh && !home);
    if (down & (kLeft | kRight)) {  // cinq lignes d'un coup
        for (int i = 0; i < (home ? 1 : 5); ++i) moveCursor(down & kLeft ? -1 : 1, false);
    }
    if (down & kA) activate(indexOf(page().selected));
}

void Ui::update(const Input& in) {
    // Actions lentes annoncées à l'écran : faites une fois l'annonce affichée.
    for (size_t i = 0; i < later_.size(); ++i) {
        if (later_[i].first > 0) continue;
        const auto fn = std::move(later_[i].second);
        later_.erase(later_.begin() + static_cast<std::ptrdiff_t>(i));
        rebuild_ = true;
        fn();
        break;
    }

    touched(in);

    uint32_t down = in.down;
    const uint32_t directions = in.held & kDirections;
    if (in.down & kDirections) {
        repeating_ = in.down & kDirections;
        repeatAt_ = in.seconds + kRepeatDelay;
    } else if ((directions & repeating_) && in.seconds >= repeatAt_) {  // tenu : la liste défile
        down |= directions & repeating_;
        repeatAt_ = in.seconds + kRepeatEvery;
    }
    if (down) buttons(down, (in.down & kDirections) != 0);

    // Jeu retiré pendant que sa page était ouverte (ajouté à l'instant : il arrive avec la liste du PC).
    while (page().kind == Kind::Game && !app_.model().find(page().id)) pop();

    if (app_.changes() != seenChanges_) {
        seenChanges_ = app_.changes();
        rebuild_ = true;
    }
    if (!awaited_.empty() && page().kind == Kind::Games && dialogs_.empty() && app_.model().find(awaited_)) {
        const std::string id = std::move(awaited_);
        awaited_.clear();
        page().selected = "game:" + id;
        openGame(id);
    }
    // Cartouche changée pendant que la page est ouverte.
    if (page().kind == Kind::Add && scan_ == Scan::Done && scanCartridge_ != app_.cartridge()) loadCandidates();
    // Comptes à rebours (prochain essai, code de Google).
    const long long second = static_cast<long long>(in.seconds);
    if (second != seenSecond_) {
        seenSecond_ = second;
        if (page().kind == Kind::Link) rebuild_ = true;
    }
    if (rebuild_) rebuild();
    loadWantedImages();
}

// ---------------------------------------------------------------- Pour les tests

bool Ui::select(const std::string& id) {
    if (rebuild_) rebuild();
    if (indexOf(id) < 0) return false;
    page().selected = id;
    page().follow = true;
    dirty_ = true;
    return true;
}

std::vector<Ui::RowView> Ui::rows() const {
    std::vector<RowView> out;
    for (const auto& r : rows_) out.push_back({r.id, r.label, r.value, r.sub, r.enabled && r.pick != nullptr});
    return out;
}

std::string Ui::title() const { return dialogs_.empty() ? page().title : dialogs_.front().title; }

// ================================================================= Mise en page

void Ui::rebuild() {
    rebuild_ = false;
    dirty_ = true;
    // Place du curseur avant : si sa ligne disparaît, il va sur celle qui la remplace.
    const int before = std::max(0, indexOf(page().selected));
    rows_ = build();
    if (indexOf(page().selected) < 0) {
        page().selected.clear();
        const int n = static_cast<int>(rows_.size());
        if (before == 0) {  // page neuve : première action (elle peut être grisée le temps d'une vérification)
            for (const auto& r : rows_) {
                if (!r.heading && r.pick) {
                    page().selected = r.id;
                    break;
                }
            }
        }
        for (int d = 0; d < n && page().selected.empty(); ++d) {
            for (int i : {before - d, before + d}) {
                if (i < 0 || i >= n || rows_[static_cast<size_t>(i)].heading) continue;
                page().selected = rows_[static_cast<size_t>(i)].id;
                break;
            }
        }
    }
    layout();
}

std::vector<std::string> Ui::wrap(const std::string& text, float size, float width) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t nl = std::min(text.find('\n', start), text.size());
        const std::string para = text.substr(start, nl - start);
        start = nl + 1;
        std::string line;
        float lineW = 0.0f;
        size_t i = 0;
        while (i < para.size()) {
            size_t end = para.find(' ', i);
            end = end == std::string::npos ? para.size() : end + 1;  // le mot et son espace
            const std::string word = para.substr(i, end - i);
            const std::string bare = word.back() == ' ' ? word.substr(0, word.size() - 1) : word;
            const float bareW = canvas_.textWidth(size, bare);
            if (lineW + bareW <= width) {
                line += word;
                lineW += word.size() == bare.size() ? bareW : canvas_.textWidth(size, word);
                i = end;
                continue;
            }
            if (bareW <= width) {
                lines.push_back(line);
                line.clear();
                lineW = 0.0f;
                continue;
            }
            // Mot plus large que la ligne (chemin...) : coupé après un séparateur, sinon où il faut.
            size_t cut = i, good = i;
            float w = lineW;
            while (cut < i + bare.size()) {
                const size_t next = nextChar(para, cut);
                const float cw = canvas_.textWidth(size, para.substr(cut, next - cut));
                if (w + cw > width) break;
                w += cw;
                cut = next;
                const char last = para[cut - 1];
                if (last == '/' || last == '\\' || last == '-' || last == '_' || last == '.') good = cut;
            }
            if (good > i) cut = good;
            if (cut == i && line.empty()) cut = nextChar(para, i);  // un caractère au moins par ligne
            lines.push_back(line + para.substr(i, cut - i));
            line.clear();
            lineW = 0.0f;
            i = cut;
        }
        lines.push_back(line);
        if (nl == text.size()) break;
    }
    for (auto& l : lines) {
        while (!l.empty() && l.back() == ' ') l.pop_back();
    }
    return lines;
}

void Ui::layout() {
    float y = 4.0f;
    for (auto& r : rows_) {
        r.y = y;
        if (r.heading) {
            r.labelLines = wrap(r.label, kSubSize, kRowW - 2 * kPad);
            r.h = 10.0f + lineHeight(kSubSize) * count(r.labelLines.size());
            y += r.h + 2.0f;
            continue;
        }
        const bool icon = !r.icon.empty();
        const float inner = kRowW - 2 * kPad - (icon ? kIcon + 8.0f : 0.0f) - (r.check ? 22.0f : 0.0f) -
                            (r.chevron ? 12.0f : 0.0f);
        float labelW = inner;
        if (!r.value.empty()) {
            const float vw = canvas_.textWidth(kValueSize, r.value);
            const float lw = canvas_.textWidth(kLabelSize, r.label);
            if (vw <= inner * 0.5f || vw + lw + 10.0f <= inner) {
                r.valueLines = {r.value};
                labelW = inner - vw - 10.0f;
            } else {  // longue (chemin...) : sous le libellé, sur autant de lignes qu'il faut
                r.valueBelow = true;
                r.valueLines = wrap(r.value, kValueSize, inner);
            }
        }
        if (!r.label.empty()) r.labelLines = wrap(r.label, kLabelSize, labelW);
        if (!r.sub.empty()) r.subLines = wrap(r.sub, kSubSize, inner - (r.dot ? 12.0f : 0.0f));
        const float text = textHeight(r);
        r.h = r.label.empty() ? text + 8.0f : std::max(icon ? kIcon + 10.0f : 34.0f, text + 14.0f);
        y += r.h + 3.0f;
    }
    contentH_ = y + 2.0f;
}

float Ui::textHeight(const Row& r) const {
    return lineHeight(kLabelSize) * count(r.labelLines.size()) + lineHeight(kSubSize) * count(r.subLines.size()) +
           (r.valueBelow ? lineHeight(kValueSize) * count(r.valueLines.size()) : 0.0f);
}

// ================================================================= Images

int Ui::image(const std::string& key) {
    const auto it = images_.find(key);
    if (it != images_.end()) {
        it->second.used = ++useCounter_;
        return it->second.id;
    }
    if (std::find(wanted_.begin(), wanted_.end(), key) == wanted_.end()) wanted_.push_back(key);
    return -1;
}

// Une image par tour au plus : la liste reste fluide pendant qu'elles arrivent.
void Ui::loadWantedImages() {
    for (size_t i = 0; i < wanted_.size(); ++i) {
        const std::string key = wanted_[i];
        ui::IconImage made;
        const ui::IconImage* source = nullptr;
        if (key.compare(0, 2, "g:") == 0) {  // jeu de la liste : "g:<id>:<version>"
            const size_t end = key.rfind(':');
            source = end > 2 ? app_.model().icon(key.substr(2, end - 2)) : nullptr;
            if (!source) continue;  // pas encore reçue
        } else {  // jeu de la console : "c:<emplacement>"
            const auto loc = iconOf_.find(key);
            if (loc != iconOf_.end() && app_.host().gameIcon(loc->second, made)) source = &made;
        }
        Texture t;  // sans image : on ne redemande pas
        t.used = ++useCounter_;
        if (source && validImage(*source)) {
            ui::IconImage small = source == &made ? std::move(made) : *source;
            png::shrink(small.width, small.height, small.rgba, kImageSize);
            t.id = canvas_.createImage(small.width, small.height, small.rgba.data());
        }
        images_[key] = t;
        wanted_.erase(wanted_.begin() + static_cast<std::ptrdiff_t>(i));
        dirty_ = dirty_ || t.id >= 0;
        break;
    }
    while (images_.size() > kMaxImages) {
        auto oldest = images_.begin();
        for (auto it = images_.begin(); it != images_.end(); ++it) {
            if (it->second.used < oldest->second.used) oldest = it;
        }
        if (oldest->second.id >= 0) canvas_.destroyImage(oldest->second.id);
        images_.erase(oldest);
    }
}

// ================================================================= Dessin

void Ui::draw() {
    if (rebuild_) rebuild();
    overflowed_ = false;
    wanted_.clear();
    drawTop();
    drawBottom();
    dirty_ = false;
    for (auto& l : later_) {
        if (l.first > 0 && --l.first > 0) dirty_ = true;
    }
}

// Une ligne dans une largeur, centrée en hauteur sur cy : rapetissée au besoin, puis sur deux lignes.
void Ui::fitLine(float x, float cy, float w, float size, Color color, const std::string& text, bool center) {
    float s = size;
    float width = canvas_.textWidth(s, text);
    while (width > w && s > kMinText) {
        s = std::max(kMinText, s - 0.5f);
        width = canvas_.textWidth(s, text);
    }
    const auto lines = width <= w ? std::vector<std::string>{text} : wrap(text, s, w);
    const float h = lineHeight(s);
    if (lines.size() > 2) overflowed_ = true;
    float y = cy - (h * count(lines.size()) - (h - s)) * 0.5f;
    for (const auto& l : lines) {
        const float lw = canvas_.textWidth(s, l);
        canvas_.text(std::floor(center ? x + (w - lw) * 0.5f : x), std::floor(y), s, color, l);
        y += h;
    }
}

// Paragraphes dans un cadre : rapetissés ensemble s'ils ne tiennent pas. Renvoie la hauteur prise.
float Ui::paragraphs(float x, float y, float w, float h, const std::vector<Para>& list, bool centerX, bool centerY) {
    float scale = 1.0f, total = 0.0f;
    std::vector<std::vector<std::string>> lines(list.size());
    for (;;) {
        total = 0.0f;
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].text.empty()) continue;
            const float size = std::max(kMinText, list[i].size * scale);
            lines[i] = wrap(list[i].text, size, w);
            total += (total > 0.0f ? list[i].gap * scale : 0.0f) + lineHeight(size) * count(lines[i].size());
        }
        if (total <= h) break;
        if (scale <= 0.6f) {
            overflowed_ = true;
            break;
        }
        scale -= 0.07f;
    }
    float top = centerY ? y + std::max(0.0f, (h - total) * 0.5f) : y;
    const float start = top;
    for (size_t i = 0; i < list.size(); ++i) {
        if (lines[i].empty()) continue;
        const float size = std::max(kMinText, list[i].size * scale);
        if (top > start) top += list[i].gap * scale;
        for (const auto& l : lines[i]) {
            const float lx = centerX ? x + (w - canvas_.textWidth(size, l)) * 0.5f : x;
            canvas_.text(std::floor(lx), std::floor(top), size, list[i].color, l);
            top += lineHeight(size);
        }
    }
    return top - y;
}

// ---------------------------------------------------------------- Écran du haut

void Ui::drawHeader() {
    canvas_.rect(0, 0, kTopWidth, kHeaderH, kBar);
    if (logoSmall_ >= 0) canvas_.image(logoSmall_, 8, 4, 18, 18);
    const std::string name = "MistyFile · " + modeName(app_.view());
    const float nameW = std::min(200.0f, canvas_.textWidth(14.0f, name));
    fitLine(32, kHeaderH * 0.5f, 200, 14.0f, kText, name, false);
    std::string state;
    Color color = kGray;
    if (app_.cloud()) {
        const bool on = app_.drive().online();
        state = on ? tr("Signed in") : tr("Not signed in");
        if (on) color = kGreen;
    } else if (app_.connected()) {
        state = app_.pcName();
        color = kGreen;
    } else if (app_.connecting()) {
        state = tr("Connecting to the PC…");
        color = kTeal;
    } else {
        state = tr("PC not connected");
    }
    const float right = kTopWidth - 10.0f;
    const float w = std::min(right - 32.0f - nameW - 26.0f, canvas_.textWidth(13.0f, state) + 0.5f);
    canvas_.disc(right - w - 9.0f, kHeaderH * 0.5f, 3.5f, color);
    fitLine(right - w, kHeaderH * 0.5f, w, 13.0f, kDim, state, false);
}

// Boutons utiles ici, sur la dernière ligne.
void Ui::drawHints(float y) {
    std::vector<std::pair<std::string, std::string>> hints = {{"A", "OK"}};
    if (!dialogs_.empty()) {
        if (dialogs_.front().buttons.size() > 1) hints.push_back({"B", dialogs_.front().buttons.back().label});
    } else {
        if (page().kind != Kind::Home) hints.push_back({"B", atRoot() ? tr("Home") : tr("Back")});
        if (atRoot() && page().kind == Kind::Games && app_.model().online() && !app_.model().games().empty()) {
            hints.push_back({"X", tr("Sync all")});
            hints.push_back({"Y", app_.cloud() ? tr("Refresh all") : tr("Check all")});
        }
        hints.push_back({"START", tr("Exit")});
    }
    canvas_.rect(8, y, kTopWidth - 16, 1, kLine);
    const float gap = 12.0f;
    const auto badge = [&](const std::string& b) { return b.size() == 1 ? 15.0f : canvas_.textWidth(9.0f, b) + 8.0f; };
    float size = 12.0f, total = 0.0f;
    for (;;) {
        total = -gap;
        for (const auto& [b, label] : hints) total += badge(b) + 4.0f + canvas_.textWidth(size, label) + gap;
        if (total <= kTopWidth - 16 || size <= 9.0f) break;
        size -= 0.5f;
    }
    if (total > kTopWidth - 16) overflowed_ = true;
    float x = kTopWidth - 8 - total;
    const float cy = y + kHintsH * 0.5f + 1.0f;
    for (const auto& [b, label] : hints) {
        const float bw = badge(b), bs = b.size() == 1 ? 11.0f : 9.0f;
        canvas_.roundRect(std::floor(x), cy - 7.5f, bw, 15.0f, 7.5f, rgb(230, 230, 230));
        canvas_.text(std::floor(x + (bw - canvas_.textWidth(bs, b)) * 0.5f), std::floor(cy - bs * 0.5f), bs, kBg, b);
        x += bw + 4.0f;
        canvas_.text(std::floor(x), std::floor(cy - size * 0.5f), size, kDim, label);
        x += canvas_.textWidth(size, label) + gap;
    }
}

void Ui::drawProgress(float y) {
    const model::Status& s = app_.model().status();
    canvas_.rect(0, y, kTopWidth, kProgressH, kHighlight);
    const std::string right = s.total > 0 ? humanSize(s.done) + " / " + humanSize(s.total) : std::string();
    const float rw = right.empty() ? 0.0f : canvas_.textWidth(12.0f, right) + 10.0f;
    fitLine(10, y + 12, kTopWidth - 20 - rw, 13.0f, kText,
            s.activity.empty() ? std::string(tr("Transfer in progress…")) : s.activity, false);
    if (!right.empty()) canvas_.text(std::floor(kTopWidth - rw), std::floor(y + 6), 12.0f, kDim, right);
    const float w = kTopWidth - 20;
    canvas_.roundRect(10, y + 25, w, 5, 2.5f, kLine);
    if (s.total == 0) return;
    const double part = static_cast<double>(std::min(s.done, s.total)) / static_cast<double>(s.total);
    if (s.done > 0) canvas_.roundRect(10, y + 25, std::max(5.0f, w * static_cast<float>(part)), 5, 2.5f, kTeal);
}

void Ui::drawPrompt(const std::string& title, const std::string& text) {
    canvas_.begin(Screen::Top, kBg);
    drawHeader();
    paragraphs(14.0f, kHeaderH + 14.0f, kTopWidth - 28.0f, kScreenHeight - kHeaderH - 28.0f,
               {{title, 19.0f, kTeal, 0.0f}, {text, 15.0f, kText, 10.0f}});
    canvas_.begin(Screen::Bottom, kBg);
    dirty_ = true;  // l'écran normal revient après la saisie
}

void Ui::drawTop() {
    canvas_.begin(Screen::Top, kBg);
    const bool home = page().kind == Kind::Home;
    if (!home) drawHeader();
    const float hintsY = kScreenHeight - kHintsH;
    const bool busy = !home && (app_.model().status().busy || app_.transferring());
    const float y0 = home ? 8.0f : kHeaderH + 8.0f;
    const float y1 = hintsY - (busy ? kProgressH : 0.0f) - 4.0f;
    const float x = 14.0f, w = kTopWidth - 28.0f;

    const int at = indexOf(page().selected);
    const Row* row = at >= 0 ? &rows_[static_cast<size_t>(at)] : nullptr;
    const GameInfo* game = nullptr;
    if (page().kind == Kind::Game) game = app_.model().find(page().id);
    else if (page().kind == Kind::Games && row && row->id.compare(0, 5, "game:") == 0) game = app_.model().find(row->id.substr(5));

    if (!dialogs_.empty()) {
        const Dialog& d = dialogs_.front();
        paragraphs(x, y0, w, y1 - y0, {{d.title, 19.0f, kTeal, 0.0f}, {d.text, 15.0f, kText, 10.0f}});
    } else if (home) {
        drawHomeTop(y0, y1);
    } else if (page().kind == Kind::Link && app_.cloud()) {
        drawGoogleTop(y0, y1);
    } else if (game) {
        drawGameTop(*game, y0, y1);
    } else {
        std::vector<Para> list;
        list.push_back({page().kind == Kind::Games ? gamesSummary() : page().title, 19.0f, kText, 0.0f});
        const bool trouble = page().kind == Kind::Link && !app_.connected() && !app_.connecting() && !app_.connectError().empty();
        list.push_back({page().intro, 14.0f, trouble ? kOrange : kDim, 8.0f});
        if (row && !row->help.empty()) {
            list.push_back({row->label, 15.0f, kTeal, 12.0f});
            list.push_back({row->help, 14.0f, kText, 3.0f});
        }
        paragraphs(x, y0, w, y1 - y0, list);
    }
    if (busy) drawProgress(hintsY - kProgressH);
    drawHints(hintsY);
}

void Ui::drawHomeTop(float y0, float y1) {
    const float logo = 84.0f, size = 38.0f;
    const float total = logo + 18.0f + canvas_.textWidth(size, "MistyFile");
    const float left = std::floor((kTopWidth - total) * 0.5f), top = y0 + 20.0f;
    if (logoLarge_ >= 0) canvas_.image(logoLarge_, left, top, logo, logo);
    canvas_.text(left + logo + 18.0f, std::floor(top + (logo - size) * 0.5f), size, kText, "MistyFile");
    const int at = indexOf(page().selected);
    const std::string help = at >= 0 ? rows_[static_cast<size_t>(at)].help : std::string();
    const float y = top + logo + 10.0f;
    paragraphs(30, y, kTopWidth - 60, y1 - y,
               {{tr("Choose how to sync: Google Drive or the local network."), 14.0f, kDim, 0.0f}, {help, 14.0f, kText, 8.0f}},
               true, true);
}

void Ui::drawGameTop(const GameInfo& g, float y0, float y1) {
    const bool online = app_.model().online();
    const float icon = 64.0f, x = 14.0f;
    const int tex = g.iconVersion ? image("g:" + g.id + ":" + std::to_string(g.iconVersion)) : -1;
    if (tex >= 0) {
        canvas_.image(tex, x, y0, icon, icon);
    } else {
        canvas_.roundRect(x, y0, icon, icon, 8, kCard);
        if (logoSmall_ >= 0) canvas_.image(logoSmall_, x + 14, y0 + 14, icon - 28, icon - 28);
    }
    // À côté de l'image : nom, sorte, puis état avec sa pastille.
    const float tx = x + icon + 12.0f, tw = kTopWidth - 14.0f - tx;
    const float used = paragraphs(tx, y0, tw, 48.0f, {{g.name, 19.0f, kText, 0.0f}, {ui::typeText(g), 13.0f, kDim, 1.0f}});
    const float vy = y0 + std::max(used, 38.0f) + 10.0f;
    const Color color = verdictColor(g);
    canvas_.disc(tx + 4.0f, vy, 4.0f, color);
    fitLine(tx + 14.0f, vy, tw - 14.0f, 15.0f, color, ui::verdictText(g, online, false), false);

    const float y = y0 + icon + 10.0f;
    const bool stale = !online && !app_.cloud() && !app_.local().offlineSince().empty();
    std::vector<Para> list;
    list.push_back({stale ? offlineNote() : ui::helpText(g, online), 14.0f, stale ? kOrange : kText, 0.0f});
    if (!g.lastMessage.empty()) list.push_back({g.lastMessage, 13.0f, g.lastOk ? kGreen : kRed, 5.0f});
    list.push_back({std::string(tr("Latest version")) + " · " + ui::latestDetail(g), 12.0f, kDim, 7.0f});
    list.push_back({std::string(tr("Last sync")) + " · " + (g.lastSync.empty() ? std::string(tr("Never")) : i18n::date(g.lastSync)),
                    12.0f, kDim, 2.0f});
    paragraphs(x, y, kTopWidth - 2 * x, y1 - y, list);
}

void Ui::drawGoogleTop(float y0, float y1) {
    using State = GoogleAccount::State;
    const float x = 14.0f, w = kTopWidth - 28.0f;
    const GoogleAccount& a = app_.drive().account();
    if (a.state != State::Waiting) {
        std::vector<Para> list = {{tr("Google account"), 19.0f, kText, 0.0f},
                                  {page().intro, 14.0f, kOrange, 8.0f},
                                  {a.error, 14.0f, a.state == State::SignedIn ? kOrange : kRed, 8.0f}};
        if (a.state == State::Starting) {
            list.push_back({tr("Asking Google for a code…"), 15.0f, kTeal, 8.0f});
        } else if (a.state == State::SignedIn) {
            list.push_back({tr("Games sent to Google Drive by another device appear here. This Switch's own games are added with \"Add a game\"."), 14.0f, kDim, 8.0f});
        } else if (page().intro.empty()) {
            list.push_back({tr("A code appears here: enter it on Google's page with a phone or a computer, then allow MistyFile to use the files it creates on your Google Drive."), 14.0f, kDim, 8.0f});
        }
        paragraphs(x, y0, w, y1 - y0, list);
        return;
    }
    // Étapes à gauche, QR code de la page à droite (modules en pixels entiers, marge blanche de 4).
    if (a.url != qrText_) {
        qrText_ = a.url;
        qrOk_ = qr::encode(a.url, qr_);
    }
    float textW = w;
    if (qrOk_) {
        const float modules = static_cast<float>(qr_.size + 8);
        const float m = std::max(2.0f, std::floor(std::min(y1 - y0, 160.0f) / modules));
        const float side = m * modules;
        const float qx = kTopWidth - 14.0f - side, qy = std::floor(y0 + (y1 - y0 - side) * 0.5f);
        canvas_.roundRect(qx, qy, side, side, 4, kText);
        for (int my = 0; my < qr_.size; ++my) {
            for (int mx = 0; mx < qr_.size;) {
                if (!qr_.dark(mx, my)) {
                    ++mx;
                    continue;
                }
                int end = mx;
                while (end < qr_.size && qr_.dark(end, my)) ++end;  // une suite de modules noirs d'un seul trait
                canvas_.rect(qx + m * static_cast<float>(mx + 4), qy + m * static_cast<float>(my + 4),
                             m * static_cast<float>(end - mx), m, rgb(0, 0, 0));
                mx = end;
            }
        }
        textW = qx - x - 12.0f;
    }
    const size_t scheme = a.url.find("://");
    const std::string shown = scheme == std::string::npos ? a.url : a.url.substr(scheme + 3);
    paragraphs(x, y0, textW, y1 - y0,
               {{tr("1. On a phone or a computer, open this page:"), 13.0f, kDim, 0.0f},
                {shown, 16.0f, kValue, 2.0f},
                {tr("2. Sign in with your Google account and enter this code:"), 13.0f, kDim, 8.0f},
                {a.userCode, 24.0f, kTeal, 3.0f},
                {tr("3. Allow MistyFile to use its files on your Google Drive. This page updates by itself."), 13.0f, kDim, 8.0f}});
}

// ---------------------------------------------------------------- Écran du bas

void Ui::drawHomeCards() {
    const float w = 148.0f, h = 172.0f, y = 18.0f;
    for (size_t i = 0; i < rows_.size() && i < 2; ++i) {
        const Row& r = rows_[i];
        const float x = i == 0 ? 8.0f : 164.0f;
        const bool on = r.id == page().selected;
        const Color c = on ? kTeal : kText, bg = on ? kHighlight : kCard;
        if (on) canvas_.roundRect(x - 2, y - 2, w + 4, h + 4, 12, kTeal);
        canvas_.roundRect(x, y, w, h, 10, bg);
        const float cx = x + w * 0.5f, cy = y + 52.0f;
        if (r.id == "cloud") {
            canvas_.disc(cx - 21, cy + 6, 14, c);
            canvas_.disc(cx - 3, cy - 7, 20, c);
            canvas_.disc(cx + 20, cy + 4, 16, c);
            canvas_.rect(cx - 21, cy + 2, 41, 18, c);
        } else {  // un PC et une console
            canvas_.roundRect(cx - 44, cy - 22, 46, 32, 4, c);
            canvas_.rect(cx - 40, cy - 18, 38, 24, bg);
            canvas_.rect(cx - 26, cy + 10, 10, 6, c);
            canvas_.rect(cx - 33, cy + 16, 24, 3, c);
            canvas_.roundRect(cx + 16, cy - 22, 30, 20, 3, c);
            canvas_.rect(cx + 21, cy - 18, 20, 12, bg);
            canvas_.roundRect(cx + 16, cy - 1, 30, 20, 3, c);
            canvas_.rect(cx + 22, cy + 3, 18, 12, bg);
            for (int d = 0; d < 3; ++d) canvas_.rect(cx + 4 + static_cast<float>(d) * 4, cy - 3, 2, 2, c);
        }
        paragraphs(x + 8, y + 90, w - 16, h - 96, {{r.label, 17.0f, c, 0.0f}, {r.sub, 12.0f, kDim, 5.0f}}, true);
    }
    fitLine(8, 215, kBottomWidth - 16, 12.0f, kFaint, "MistyFile " + app_.version(), true);
}

void Ui::drawRow(const Row& r, float y, bool focused) {
    const float x = kRowX, w = kRowW;
    if (r.heading) {
        float ty = y + 7.0f;
        for (const auto& l : r.labelLines) {
            canvas_.text(x + 4, std::floor(ty), kSubSize, kDim, l);
            ty += lineHeight(kSubSize);
        }
        return;
    }
    const bool bare = r.label.empty();  // texte seul : pas de fond
    const bool active = r.enabled && r.pick != nullptr;
    if (focused) canvas_.roundRect(x - 2, y - 2, w + 4, r.h + 4, 7, active ? kTeal : kLine);
    if (focused || (active && !bare)) {
        const Color bg = r.id == pressed_ && active ? kLine : r.primary && active ? kPrimary : focused ? kHighlight : kCard;
        canvas_.roundRect(x, y, w, r.h, 5, bg);
    }
    float left = x + kPad;
    if (!r.icon.empty()) {
        const float iy = std::floor(y + (r.h - kIcon) * 0.5f);
        const int tex = r.icon == "-" ? -1 : image(r.icon);
        if (tex >= 0) {
            canvas_.image(tex, left, iy, kIcon, kIcon);
        } else {
            canvas_.roundRect(left, iy, kIcon, kIcon, 5, kLine);
            if (logoSmall_ >= 0) canvas_.image(logoSmall_, left + 8, iy + 8, kIcon - 16, kIcon - 16);
        }
        left += kIcon + 8.0f;
    }
    if (r.check) {
        const float cy = y + r.h * 0.5f;
        canvas_.disc(left + 7, cy, 7, r.checked ? kTeal : kFaint);
        canvas_.disc(left + 7, cy, 5, focused ? kHighlight : kCard);
        if (r.checked) canvas_.disc(left + 7, cy, 3, kTeal);
        left += 22.0f;
    }
    const bool info = !r.pick;  // renseignement, pas un bouton grisé
    const Color label = !r.enabled ? kFaint : r.labelColor ? r.labelColor : info ? kDim : kText;
    const Color value = !r.enabled ? kFaint : r.valueColor ? r.valueColor : kText;
    if (!r.valueBelow && !r.valueLines.empty()) {
        const float right = x + w - kPad - (r.chevron ? 12.0f : 0.0f);
        const float vw = canvas_.textWidth(kValueSize, r.valueLines[0]);
        canvas_.text(std::floor(right - vw), std::floor(y + (r.h - kValueSize) * 0.5f), kValueSize, value, r.valueLines[0]);
    }
    float ty = y + (r.h - textHeight(r)) * 0.5f;
    for (const auto& l : r.labelLines) {
        canvas_.text(std::floor(left), std::floor(ty), kLabelSize, label, l);
        ty += lineHeight(kLabelSize);
    }
    if (r.valueBelow) {
        for (const auto& l : r.valueLines) {
            canvas_.text(std::floor(left), std::floor(ty), kValueSize, value, l);
            ty += lineHeight(kValueSize);
        }
    }
    if (r.dot) {
        canvas_.disc(left + 4, ty + kSubSize * 0.5f + 0.5f, 3.5f, r.dot);
        left += 12.0f;
    }
    for (const auto& l : r.subLines) {
        canvas_.text(std::floor(left), std::floor(ty), kSubSize, !r.enabled ? kFaint : r.dot ? r.dot : kDim, l);
        ty += lineHeight(kSubSize);
    }
    if (r.chevron) {
        const float cx = x + w - kPad - 6, cy = std::floor(y + r.h * 0.5f);
        for (int i = 0; i < 5; ++i) {
            canvas_.rect(cx + static_cast<float>(i), cy - 5 + static_cast<float>(i), 2, 1, kDim);
            canvas_.rect(cx + static_cast<float>(i), cy + 4 - static_cast<float>(i), 2, 1, kDim);
        }
    }
}

void Ui::drawDialogButtons() {
    const Dialog& d = dialogs_.front();
    float y = dialogTop();
    for (size_t i = 0; i < d.buttons.size(); ++i, y += kDialogButtonH + kDialogGap) {
        const auto& b = d.buttons[i];
        const bool on = static_cast<int>(i) == d.focus;
        if (on) canvas_.roundRect(14, y - 2, kBottomWidth - 28, kDialogButtonH + 4, 9, kTeal);
        canvas_.roundRect(16, y, kBottomWidth - 32, kDialogButtonH, 7, b.primary ? kPrimary : on ? kHighlight : kCard);
        fitLine(24, y + kDialogButtonH * 0.5f, kBottomWidth - 48, 16.0f, b.danger ? kRed : kText, b.label, true);
    }
}

void Ui::drawList() {
    const float top = viewTop(), view = viewBottom() - top;
    const float most = std::max(0.0f, contentH_ - view);
    Page& p = page();
    if (p.follow) {  // ligne choisie visible, avec le titre de sa section si c'est la première
        for (size_t i = 0; i < rows_.size(); ++i) {
            const Row& r = rows_[i];
            if (r.id != p.selected || r.heading) continue;
            const bool first = std::all_of(rows_.begin(), rows_.begin() + static_cast<std::ptrdiff_t>(i),
                                           [](const Row& above) { return above.heading; });
            const float a = first ? 0.0f : r.y - 4.0f, b = r.y + r.h + 4.0f;
            if (b > p.scroll + view) p.scroll = b - view;
            if (a < p.scroll) p.scroll = a;
        }
    }
    p.scroll = std::clamp(p.scroll, 0.0f, most);
    for (const auto& r : rows_) {
        const float y = std::floor(top + r.y - p.scroll);
        if (y + r.h + 2 < top || y - 2 > top + view) continue;
        drawRow(r, y, r.id == p.selected && !r.heading);
    }
    if (most > 0.0f) {
        const float h = std::max(18.0f, view * view / contentH_);
        canvas_.rect(kBottomWidth - 5, top + (view - h) * p.scroll / most, 3, h, kFaint);
    }
}

void Ui::drawBottom() {
    canvas_.begin(Screen::Bottom, kBg);
    const bool dialog = !dialogs_.empty();
    if (!dialog && page().kind == Kind::Home) return drawHomeCards();
    if (dialog) drawDialogButtons();
    else drawList();

    // Titre, par-dessus les lignes qui défilent.
    canvas_.rect(0, 0, kBottomWidth, kTitleH, kBar);
    const bool root = atRoot() && !dialog;
    if (!root && !dialog) {  // « < » : retour au stylet
        for (int i = 0; i < 7; ++i) {
            canvas_.rect(11 + static_cast<float>(i), kTitleH * 0.5f - 1 - static_cast<float>(i), 2, 2, kTeal);
            canvas_.rect(11 + static_cast<float>(i), kTitleH * 0.5f - 1 + static_cast<float>(i), 2, 2, kTeal);
        }
    }
    const float tx = root || dialog ? 10.0f : 28.0f;
    fitLine(tx, kTitleH * 0.5f, kBottomWidth - tx - 10.0f, 15.0f, kText, title(), root || dialog);
    if (!root) return;

    const float y = kScreenHeight - kTabsH, w = kBottomWidth / 4;
    canvas_.rect(0, y, kBottomWidth, kTabsH, kBar);
    const std::string labels[] = {tr("Games"), tr("Add"), app_.cloud() ? "Google" : "PC", tr("More")};
    for (size_t i = 0; i < 4; ++i) {
        const float x = w * count(i);
        const bool on = tabOrder()[i] == page().kind;
        if (on) {
            canvas_.rect(x, y, w, kTabsH, kHighlight);
            canvas_.rect(x + 8, y, w - 16, 2, kTeal);
        }
        fitLine(x + 6, y + kTabsH * 0.5f + 1, w - 12, 14.0f, on ? kTeal : kDim, labels[i], true);
    }
}

}  // namespace sb::compact
