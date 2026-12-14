#pragma once

// Dessin des deux écrans par la puce graphique de la 3DS (citro2d), avec la police de la console.
// Disques et coins arrondis : petites images lissées, calculées une fois par rayon.
// Lettres : réduites une fois à leur taille exacte, en moyennant tous les pixels de la police. La
// puce graphique, elle, en sauterait : à ces tailles, des traits entiers disparaîtraient.

#include <citro2d.h>

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "canvas.hpp"

namespace ctr {

class CtrCanvas : public sb::compact::Canvas {
public:
    ~CtrCanvas() override { exit(); }
    bool init();
    void exit();

    // Une image complète : draw() appelle begin() pour chaque écran.
    template <class Draw>
    void frame(Draw draw) {
        if (!startFrame()) return;
        draw();
        endFrame();
    }

    void begin(sb::compact::Screen screen, sb::compact::Color background) override;
    void rect(float x, float y, float w, float h, sb::compact::Color color) override;
    void disc(float cx, float cy, float radius, sb::compact::Color color) override;
    void text(float x, float y, float size, sb::compact::Color color, const std::string& text) override;
    float textWidth(float size, const std::string& text) override;
    void image(int id, float x, float y, float w, float h) override;
    int createImage(int w, int h, const uint8_t* rgba) override;
    void destroyImage(int id) override;

protected:
    void corner(float x, float y, float r, int quarter, sb::compact::Color color) override;

private:
    struct Texture {
        C3D_Tex tex{};
        int w = 0, h = 0;
        ~Texture();
        bool ok = false;
    };
    bool startFrame();
    void endFrame();
    // Morceau (en pixels) d'une image, étiré dans un rectangle de l'écran.
    void part(Texture& t, float sx, float sy, float sw, float sh, float x, float y, float w, float h,
              const sb::compact::Color* color);
    Texture* round(float radius);  // disque blanc de ce rayon
    float advance(uint32_t codepoint);
    struct Glyph {
        uint16_t x = 0, y = 0;  // place dans l'image des lettres
        uint8_t w = 0, h = 0;   // 0 : rien à dessiner (espace)
        int8_t dx = 0, dy = 0;  // décalage à l'écran
    };
    // Lettre à cette taille, posée à `phase` quarts de pixel. nullptr : plus de place avant la prochaine image.
    const Glyph* glyph(uint32_t codepoint, int size4, int phase);

    bool ready_ = false, inFrame_ = false;
    C3D_RenderTarget* top_ = nullptr;
    C3D_RenderTarget* bottom_ = nullptr;
    Texture letters_;  // toutes les lettres déjà dessinées
    std::unordered_map<uint32_t, Glyph> glyphs_;
    int penX_ = 0, penY_ = 0, rowH_ = 0;
    bool lettersChanged_ = false, lettersFull_ = false;
    std::map<int, std::unique_ptr<Texture>> images_;
    std::map<int, std::unique_ptr<Texture>> rounds_;       // rayon x 2
    std::vector<std::unique_ptr<Texture>> retired_;        // peut-être encore lues par la puce graphique
    std::vector<float> widths_;                            // largeur des lettres courantes (-1 : pas encore lue)
    int nextId_ = 1;
};

}  // namespace ctr
