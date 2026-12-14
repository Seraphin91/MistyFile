#include "ctr_titles.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "ctr_fs.hpp"
#include "ds_media.hpp"

namespace ctr {
namespace {

// Jeux (0004 0000) et démos (0004 0002). Ni mises à jour, ni applications de la console, ni DSiWare.
bool isGame(u64 id) {
    const u32 high = static_cast<u32>(id >> 32);
    return high == 0x00040000 || high == 0x00040002;
}

std::vector<u64> titleIds(FS_MediaType media) {
    u32 count = 0;
    std::vector<u64> ids;
    if (R_FAILED(AM_GetTitleCount(media, &count)) || count == 0) return ids;
    ids.resize(count);
    u32 read = 0;
    if (R_FAILED(AM_GetTitleList(&read, media, count, ids.data()))) read = 0;
    ids.resize(std::min(read, count));
    ids.erase(std::remove_if(ids.begin(), ids.end(), [](u64 id) { return !isGame(id); }), ids.end());
    return ids;
}

bool before(const Title& a, const Title& b) {
    return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(), [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y));
    });
}

}  // namespace

std::string idToHex(u64 id) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%08lX%08lX", static_cast<unsigned long>(id >> 32), static_cast<unsigned long>(id & 0xFFFFFFFFu));
    return buf;
}

bool idFromHex(const std::string& hex, u64& id) {
    if (hex.size() != 16) return false;
    id = 0;
    for (char c : hex) {
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        id = (id << 4) | static_cast<u64>(v);
    }
    return true;
}

Titles::~Titles() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    if (worker_.joinable()) worker_.join();
}

void Titles::start(int language) {
    language_ = language;
    worker_ = std::thread([this] { scan(); });
}

// Nom et image du jeu. false : pas de save.
bool Titles::read(FS_MediaType media, u64 id, Title& out) const {
    Volume save;
    if (R_FAILED(save.openSave(media, id))) return false;
    save.close();
    out.id = id;
    out.media = media;

    const u32 archive[4] = {static_cast<u32>(id), static_cast<u32>(id >> 32), static_cast<u32>(media), 0};
    static const u32 kIconFile[5] = {0, 0, 2, 0x6E6F6369 /* "icon" */, 0};
    Handle file = 0;
    if (R_SUCCEEDED(FSUSER_OpenFileDirectly(&file, ARCHIVE_SAVEDATA_AND_CONTENT, {PATH_BINARY, sizeof(archive), archive},
                                            {PATH_BINARY, sizeof(kIconFile), kIconFile}, FS_OPEN_READ, 0))) {
        std::vector<uint8_t> smdh(sb::dsmedia::kSmdhSize);
        u32 got = 0;
        if (R_SUCCEEDED(FSFILE_Read(file, &got, 0, smdh.data(), static_cast<u32>(smdh.size())))) {
            out.name = sb::dsmedia::smdhName(smdh.data(), got, language_);
            sb::dsmedia::smdhIcon(smdh.data(), got, out.icon);
        }
        FSFILE_Close(file);
    }
    if (out.name.empty()) out.name = idToHex(id);
    return true;
}

void Titles::scan() {
    std::vector<Title> found;
    for (u64 id : titleIds(MEDIATYPE_SD)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) break;
        }
        Title t;
        if (read(MEDIATYPE_SD, id, t)) found.push_back(std::move(t));
    }
    std::sort(found.begin(), found.end(), before);
    std::lock_guard<std::mutex> lock(mutex_);
    sd_ = std::move(found);
    done_ = true;
    ready_.notify_all();
}

bool Titles::slotState(FS_CardType& type) {
    bool inserted = false, powered = true;
    if (R_FAILED(FSUSER_CardSlotIsInserted(&inserted)) || !inserted) return false;
    // Insérée après le lancement, la cartouche peut être hors tension : elle répondra au passage suivant.
    if (R_SUCCEEDED(FSUSER_CardSlotGetCardIFPowerStatus(&powered)) && !powered) FSUSER_CardSlotPowerOn(&powered);
    return R_SUCCEEDED(FSUSER_GetCardType(&type));
}

// Avec le verrou.
void Titles::refreshCard() {
    FS_CardType type = CARD_CTR;
    u64 id = 0;
    if (slotState(type) && type == CARD_CTR) {
        const std::vector<u64> ids = titleIds(MEDIATYPE_GAME_CARD);
        if (!ids.empty()) id = ids.front();
    }
    if (id == cardId_ && (id == 0 || !card_.empty())) return;
    cardId_ = id;
    card_.clear();
    Title t;
    if (id != 0 && read(MEDIATYPE_GAME_CARD, id, t)) card_.push_back(std::move(t));
}

std::vector<Title> Titles::list() {
    std::unique_lock<std::mutex> lock(mutex_);
    ready_.wait(lock, [this] { return done_; });
    refreshCard();
    std::vector<Title> out = card_;
    out.insert(out.end(), sd_.begin(), sd_.end());
    return out;
}

bool Titles::find(u64 id, Title& out) {
    std::unique_lock<std::mutex> lock(mutex_);
    ready_.wait(lock, [this] { return done_; });
    for (const std::vector<Title>* from : {&sd_, &card_}) {
        for (const auto& t : *from) {
            if (t.id != id) continue;
            out = t;
            return true;
        }
    }
    return false;
}

// Sans la liste : un jeu installé ou lancé pour la première fois depuis le démarrage compte aussi.
bool Titles::installed(u64 id) const {
    AM_TitleEntry entry{};
    u64 wanted = id;
    return R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &wanted, &entry)) && entry.titleID == id;
}

bool Titles::cardInserted(u64 id) {
    std::lock_guard<std::mutex> lock(mutex_);
    refreshCard();
    return cardId_ != 0 && cardId_ == id;
}

u64 Titles::slot() {
    FS_CardType type = CARD_CTR;
    const bool present = slotState(type);
    if (present && type != CARD_CTR) return kDsCard;
    std::lock_guard<std::mutex> lock(mutex_);
    // Cartouche déjà lue : inutile de la relire à chaque fois. Juste insérée, elle met un instant à répondre.
    if (!present || cardId_ == 0) refreshCard();
    return cardId_;
}

}  // namespace ctr
