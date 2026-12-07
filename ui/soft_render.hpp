#pragma once

// Rendu de Dear ImGui sans carte graphique : les triangles sont dessinés par le
// processeur dans une image en mémoire (pixels RGBA, 1 octet par composante).
// Sert à l'app Switch (écran 1280 x 720) et aux tests (captures PNG sur le PC).

#include <cstdint>

#include "imgui.h"

namespace sb::ui {

class SoftRenderer {
public:
    SoftRenderer() = default;
    ~SoftRenderer() = default;
    SoftRenderer(const SoftRenderer&) = delete;
    SoftRenderer& operator=(const SoftRenderer&) = delete;

    // À appeler après ImGui::CreateContext (déclare la gestion des textures).
    void init();
    // Avant ImGui::DestroyContext : libère les textures d'ImGui.
    void shutdown();

    // Dessine l'image ImGui ; stride en pixels. Les pixels sont des ImU32 (IM_COL32).
    void render(ImDrawData* drawData, uint32_t* pixels, int width, int height, int stride);

    // Image fournie par l'app (pixels RGBA, w x h).
    static ImTextureID createTexture(int width, int height, const uint8_t* rgba);
    static void destroyTexture(ImTextureID id);
};

}  // namespace sb::ui
