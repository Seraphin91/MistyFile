#pragma once

// Jeux 3DS de la console qui ont une save : installés sur la carte SD, et la cartouche insérée.
// La liste (noms et images) est lue une fois au démarrage, en arrière-plan ; ensuite, seule la
// cartouche est regardée de nouveau, quand elle change.

#include <3ds.h>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ctr {

struct Title {
    u64 id = 0;
    FS_MediaType media = MEDIATYPE_SD;
    std::string name;
    std::vector<uint16_t> icon;  // 48 x 48, RGB565 par tuiles ; vide : pas d'image
};

std::string idToHex(u64 id);
bool idFromHex(const std::string& hex, u64& id);

class Titles {
public:
    ~Titles();
    void start(int language);  // commence la lecture en arrière-plan
    // Jeux avec une save : la cartouche, puis les jeux installés triés par nom (le même jeu peut y
    // être deux fois). Attend la fin de la première lecture.
    std::vector<Title> list();
    bool installed(u64 id) const;
    bool cardInserted(u64 id);  // la cartouche de ce jeu, et pas une autre
    bool find(u64 id, Title& out);  // nom et image, cartouche ou installé

    // Ce qui est dans le lecteur : 0 (vide), kDsCard ou l'identifiant du jeu. Peu coûteux.
    static constexpr u64 kDsCard = 1;
    u64 slot();

private:
    void scan();
    void refreshCard();
    static bool slotState(FS_CardType& type);  // false : lecteur vide
    bool read(FS_MediaType media, u64 id, Title& out) const;

    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable ready_;
    bool done_ = false;
    bool stop_ = false;
    int language_ = 1;
    std::vector<Title> sd_;
    u64 cardId_ = 0;  // cartouche insérée, avec ou sans save (0 : aucune)
    std::vector<Title> card_;
};

}  // namespace ctr
