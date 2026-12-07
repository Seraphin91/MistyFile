#include "icons.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "i18n.hpp"

#ifdef _WIN32
#include <objbase.h>
#include <wincodec.h>
#endif

namespace sb::pc {
namespace {

constexpr uint32_t kMagic = 0x43494253;  // "SBIC"

#ifdef _WIN32
template <class T>
struct Com {
    T* p = nullptr;
    ~Com() {
        if (p) p->Release();
    }
    T** put() { return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

// COM doit être prêt sur le thread qui décode (thread de l'interface ou thread réseau).
struct ComScope {
    bool owned = false;
    ComScope() { owned = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
    ~ComScope() {
        if (owned) CoUninitialize();
    }
};

bool hrFail(HRESULT hr, const char* what, std::string& err) {
    if (SUCCEEDED(hr)) return false;
    char code[16];
    std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));
    err = std::string(tr(what)) + " (" + code + ")";  // what : texte marqué N_
    return true;
}

bool decodeFrom(IWICImagingFactory* factory, IWICBitmapDecoder* decoder, int size, Image& out, std::string& err) {
    Com<IWICBitmapFrameDecode> frame;
    if (hrFail(decoder->GetFrame(0, frame.put()), N_("Unreadable image"), err)) return false;
    UINT w = 0, h = 0;
    if (hrFail(frame->GetSize(&w, &h), N_("Unreadable image"), err) || w == 0 || h == 0) {
        if (err.empty()) err = tr("Empty image");
        return false;
    }
    // Taille finale en gardant les proportions, puis centrage dans un carré.
    const double scale = std::min(static_cast<double>(size) / w, static_cast<double>(size) / h);
    const UINT sw = std::max<UINT>(1, static_cast<UINT>(w * scale + 0.5));
    const UINT sh = std::max<UINT>(1, static_cast<UINT>(h * scale + 0.5));

    Com<IWICBitmapScaler> scaler;
    if (hrFail(factory->CreateBitmapScaler(scaler.put()), N_("Unable to resize the image"), err)) return false;
    if (hrFail(scaler->Initialize(frame.p, sw, sh, WICBitmapInterpolationModeFant), N_("Unable to resize the image"),
               err)) {
        return false;
    }
    Com<IWICFormatConverter> converter;
    if (hrFail(factory->CreateFormatConverter(converter.put()), N_("Unable to convert the image"), err)) return false;
    if (hrFail(converter->Initialize(scaler.p, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom),
               N_("Unable to convert the image"), err)) {
        return false;
    }
    std::vector<uint8_t> pixels(static_cast<size_t>(sw) * sh * 4);
    if (hrFail(converter->CopyPixels(nullptr, sw * 4, static_cast<UINT>(pixels.size()), pixels.data()),
               N_("Unable to read the pixels"), err)) {
        return false;
    }
    out.width = size;
    out.height = size;
    out.rgba.assign(static_cast<size_t>(size) * size * 4, 0);
    const UINT ox = (static_cast<UINT>(size) - sw) / 2;
    const UINT oy = (static_cast<UINT>(size) - sh) / 2;
    for (UINT y = 0; y < sh; ++y) {
        std::memcpy(&out.rgba[((oy + y) * static_cast<size_t>(size) + ox) * 4], &pixels[y * static_cast<size_t>(sw) * 4],
                    static_cast<size_t>(sw) * 4);
    }
    return true;
}

bool makeFactory(Com<IWICImagingFactory>& factory, std::string& err) {
    return !hrFail(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                    reinterpret_cast<void**>(factory.put())),
                   N_("Windows imaging component unavailable"), err);
}
#endif

}  // namespace

bool decodeImage(const std::string& bytes, int size, Image& out, std::string& err) {
#ifdef _WIN32
    ComScope com;
    Com<IWICImagingFactory> factory;
    if (!makeFactory(factory, err)) return false;
    Com<IWICStream> stream;
    if (hrFail(factory->CreateStream(stream.put()), N_("Unreadable image"), err)) return false;
    if (hrFail(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())),
                                            static_cast<DWORD>(bytes.size())),
               N_("Unreadable image"), err)) {
        return false;
    }
    Com<IWICBitmapDecoder> decoder;
    if (hrFail(factory->CreateDecoderFromStream(stream.p, nullptr, WICDecodeMetadataCacheOnDemand, decoder.put()),
               N_("Unknown image format"), err)) {
        return false;
    }
    return decodeFrom(factory.p, decoder.p, size, out, err);
#else
    (void)bytes;
    (void)size;
    (void)out;
    err = tr("Images are not supported on this system");
    return false;
#endif
}

bool decodeImageFile(const std::filesystem::path& file, int size, Image& out, std::string& err) {
#ifdef _WIN32
    ComScope com;
    Com<IWICImagingFactory> factory;
    if (!makeFactory(factory, err)) return false;
    Com<IWICBitmapDecoder> decoder;
    if (hrFail(factory->CreateDecoderFromFilename(file.wstring().c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, decoder.put()),
               N_("Unreadable image or unknown format"), err)) {
        return false;
    }
    return decodeFrom(factory.p, decoder.p, size, out, err);
#else
    (void)file;
    (void)size;
    (void)out;
    err = tr("Images are not supported on this system");
    return false;
#endif
}

bool encodeJpeg(const Image& image, std::string& out, std::string& err) {
#ifdef _WIN32
    ComScope com;
    Com<IWICImagingFactory> factory;
    if (!makeFactory(factory, err)) return false;
    Com<IStream> mem;
    if (hrFail(CreateStreamOnHGlobal(nullptr, TRUE, mem.put()), N_("Not enough memory"), err)) return false;
    Com<IWICBitmapEncoder> encoder;
    if (hrFail(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, encoder.put()), N_("JPEG encoder missing"), err))
        return false;
    if (hrFail(encoder->Initialize(mem.p, WICBitmapEncoderNoCache), N_("Unable to encode the image"), err)) return false;
    Com<IWICBitmapFrameEncode> frame;
    if (hrFail(encoder->CreateNewFrame(frame.put(), nullptr), N_("Unable to encode the image"), err)) return false;
    if (hrFail(frame->Initialize(nullptr), N_("Unable to encode the image"), err)) return false;
    frame->SetSize(static_cast<UINT>(image.width), static_cast<UINT>(image.height));
    // JPEG : 24 bits, on retire l'alpha.
    std::vector<uint8_t> bgr(static_cast<size_t>(image.width) * image.height * 3);
    for (size_t i = 0, n = static_cast<size_t>(image.width) * image.height; i < n; ++i) {
        bgr[i * 3 + 0] = image.rgba[i * 4 + 2];
        bgr[i * 3 + 1] = image.rgba[i * 4 + 1];
        bgr[i * 3 + 2] = image.rgba[i * 4 + 0];
    }
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    frame->SetPixelFormat(&format);
    if (hrFail(frame->WritePixels(static_cast<UINT>(image.height), static_cast<UINT>(image.width) * 3,
                                  static_cast<UINT>(bgr.size()), bgr.data()),
               N_("Unable to encode the image"), err)) {
        return false;
    }
    if (hrFail(frame->Commit(), N_("Unable to encode the image"), err) || hrFail(encoder->Commit(), N_("Unable to encode the image"), err))
        return false;
    HGLOBAL global = nullptr;
    if (hrFail(GetHGlobalFromStream(mem.p, &global), N_("Unable to encode the image"), err)) return false;
    STATSTG stat{};
    mem->Stat(&stat, STATFLAG_NONAME);
    const void* data = GlobalLock(global);
    out.assign(static_cast<const char*>(data), static_cast<size_t>(stat.cbSize.QuadPart));
    GlobalUnlock(global);
    return true;
#else
    (void)image;
    (void)out;
    err = tr("Images are not supported on this system");
    return false;
#endif
}

bool saveIcon(const std::filesystem::path& file, const Image& image, std::string& err) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const std::filesystem::path tmp = file.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        const uint32_t header[3] = {kMagic, static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height)};
        out.write(reinterpret_cast<const char*>(header), sizeof(header));
        out.write(reinterpret_cast<const char*>(image.rgba.data()), static_cast<std::streamsize>(image.rgba.size()));
        if (!out) {
            err = tr("Unable to save the image");
            return false;
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        err = trf("Unable to save the image: {0}", ec.message());
        return false;
    }
    return true;
}

bool loadIcon(const std::filesystem::path& file, Image& image) {
    std::ifstream in(file, std::ios::binary);
    uint32_t header[3] = {};
    if (!in.read(reinterpret_cast<char*>(header), sizeof(header)) || header[0] != kMagic || header[1] == 0 ||
        header[1] > 1024 || header[2] == 0 || header[2] > 1024) {
        return false;
    }
    image.width = static_cast<int>(header[1]);
    image.height = static_cast<int>(header[2]);
    image.rgba.assign(static_cast<size_t>(image.width) * image.height * 4, 0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(image.rgba.data()),
                                     static_cast<std::streamsize>(image.rgba.size())));
}

}  // namespace sb::pc
