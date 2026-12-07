#include "nx_titles.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <memory>

#include "i18n.hpp"

namespace nx {
namespace {

bool sameUid(const AccountUid& a, const AccountUid& b) { return a.uid[0] == b.uid[0] && a.uid[1] == b.uid[1]; }

void fillFromControlData(GameInfo& game) {
    auto data = std::make_unique<NsApplicationControlData>();
    u64 actualSize = 0;
    const Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, game.applicationId,
                                                  data.get(), sizeof(NsApplicationControlData), &actualSize);
    if (R_FAILED(rc) || actualSize < sizeof(data->nacp)) return;

    NacpLanguageEntry* lang = nullptr;
    if (R_SUCCEEDED(nacpGetLanguageEntry(&data->nacp, &lang)) && lang && lang->name[0] != '\0') {
        game.name.assign(lang->name, strnlen(lang->name, sizeof(lang->name)));
    }
    game.journalSize = data->nacp.user_account_save_data_journal_size;
}

}  // namespace

std::string toHex16(u64 value) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016" PRIX64, static_cast<uint64_t>(value));
    return buf;
}

std::vector<UserInfo> listUsers() {
    std::vector<UserInfo> out;
    AccountUid uids[ACC_USER_LIST_SIZE];
    s32 total = 0;
    if (R_FAILED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &total))) return out;

    for (s32 i = 0; i < total; ++i) {
        UserInfo user;
        user.uid = uids[i];
        user.name = sb::trf("User {0}", i + 1);
        AccountProfile profile;
        if (R_SUCCEEDED(accountGetProfile(&profile, uids[i]))) {
            AccountProfileBase base;
            std::memset(&base, 0, sizeof(base));
            if (R_SUCCEEDED(accountProfileGet(&profile, nullptr, &base)) && base.nickname[0] != '\0') {
                user.name.assign(base.nickname, strnlen(base.nickname, sizeof(base.nickname)));
            }
            accountProfileClose(&profile);
        }
        out.push_back(user);
    }
    return out;
}

std::vector<GameInfo> listGamesWithSave(const AccountUid& uid) {
    std::vector<GameInfo> out;
    FsSaveDataInfoReader reader;
    if (R_FAILED(fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User))) return out;

    FsSaveDataInfo info;
    s64 count = 0;
    while (R_SUCCEEDED(fsSaveDataInfoReaderRead(&reader, &info, 1, &count)) && count > 0) {
        if (info.save_data_type != FsSaveDataType_Account || !sameUid(info.uid, uid)) continue;
        GameInfo game;
        game.applicationId = info.application_id;
        game.idHex = toHex16(info.application_id);
        game.name = game.idHex;
        fillFromControlData(game);
        out.push_back(game);
    }
    fsSaveDataInfoReaderClose(&reader);

    std::sort(out.begin(), out.end(), [](const GameInfo& a, const GameInfo& b) { return a.name < b.name; });
    return out;
}

bool isGameRunning(u64 applicationId) {
    // Lancé "par-dessus un jeu" (en maintenant R), c'est nous qui sommes le jeu :
    // aucun autre jeu ne peut tourner.
    const AppletType type = appletGetAppletType();
    if (type == AppletType_Application || type == AppletType_SystemApplication) return false;

    u64 pid = 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid))) return false;  // aucun jeu ouvert
    u64 programId = 0;
    if (R_FAILED(pminfoGetProgramId(&programId, pid))) return true;   // inconnu : prudence
    return programId == applicationId;
}

}  // namespace nx

namespace nx {

std::string uidToHex(const AccountUid& uid) { return toHex16(uid.uid[0]) + toHex16(uid.uid[1]); }

bool u64FromHex(const std::string& hex, u64& out) {
    if (hex.empty() || hex.size() > 16) return false;
    u64 value = 0;
    for (char c : hex) {
        int digit;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return false;
        value = (value << 4) | static_cast<u64>(digit);
    }
    out = value;
    return true;
}

bool uidFromHex(const std::string& hex, AccountUid& out) {
    if (hex.size() != 32) return false;
    return u64FromHex(hex.substr(0, 16), out.uid[0]) && u64FromHex(hex.substr(16), out.uid[1]);
}

bool lookupGame(u64 applicationId, GameInfo& out) {
    out = GameInfo();
    out.applicationId = applicationId;
    out.idHex = toHex16(applicationId);
    out.name = out.idHex;
    fillFromControlData(out);
    return out.name != out.idHex;
}

}  // namespace nx
