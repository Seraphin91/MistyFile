#pragma once

// Surface de dessin des petites consoles (3DS) : rectangles, disques, images et texte, sur deux
// écrans. La console dessine avec sa puce graphique (3ds/source/canvas_ctr), les tests avec le
// processeur du PC (images PNG). Coordonnées en pixels, texte placé par son coin haut gauche.

#include <cstdint>
#include <string>

namespace sb::compact {

using Color = uint32_t;  // 0xAABBGGRR (octets rouge, vert, bleu, opacité en mémoire)
constexpr Color rgb(int r, int g, int b, int a = 255) {
    return static_cast<Color>(r) | (static_cast<Color>(g) << 8) | (static_cast<Color>(b) << 16) |
           (static_cast<Color>(a) << 24);
}

enum class Screen { Top, Bottom };
constexpr float kTopWidth = 400.0f;
constexpr float kBottomWidth = 320.0f;
constexpr float kScreenHeight = 240.0f;

class Canvas {
public:
    virtual ~Canvas() = default;

    // Tout ce qui suit est dessiné sur cet écran, d'abord rempli de cette couleur.
    virtual void begin(Screen screen, Color background) = 0;
    virtual void rect(float x, float y, float w, float h, Color color) = 0;
    virtual void disc(float cx, float cy, float radius, Color color) = 0;
    // size : hauteur d'une ligne de texte, en pixels. Une seule ligne (pas de retour).
    virtual void text(float x, float y, float size, Color color, const std::string& text) = 0;
    virtual float textWidth(float size, const std::string& text) = 0;
    virtual void image(int id, float x, float y, float w, float h) = 0;

    // Image RGBA (128 x 128 au plus). -1 : impossible. À créer et supprimer hors du dessin.
    virtual int createImage(int w, int h, const uint8_t* rgba) = 0;
    virtual void destroyImage(int id) = 0;

    // Rectangle aux coins arrondis.
    void roundRect(float x, float y, float w, float h, float radius, Color color) {
        const float r = radius * 2 > h ? h / 2 : radius;
        if (r < 1.0f) return rect(x, y, w, h, color);
        rect(x + r, y, w - 2 * r, h, color);
        rect(x, y + r, r, h - 2 * r, color);
        rect(x + w - r, y + r, r, h - 2 * r, color);
        corner(x, y, r, 0, color);
        corner(x + w - r, y, r, 1, color);
        corner(x, y + h - r, r, 2, color);
        corner(x + w - r, y + h - r, r, 3, color);
    }

protected:
    // Quart de disque, dans le carré (x, y, r, r) ; quarter : 0 haut gauche, 1 haut droite,
    // 2 bas gauche, 3 bas droite.
    virtual void corner(float x, float y, float r, int quarter, Color color) = 0;
};

}  // namespace sb::compact
