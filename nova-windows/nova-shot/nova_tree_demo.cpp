// Offline demo of the curved tree (theme style/branch: curve): plays a typed
// sentence through the same NovaRenderer code the panel uses, on a fake clock.
// usage: nova_tree_demo.exe stills <out-dir> <theme.yaml> [scale=2]
//        nova_tree_demo.exe video <out.bgra> <theme.yaml> [scale=2] [fps=60]
//          [up]   raw BGRA frames; prints WxH for ffmpeg -f rawvideo
#define NOMINMAX
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../WeaselUI/NovaRenderer.h"

using Microsoft::WRL::ComPtr;
using namespace weasel;

namespace {

double g_now = 1000;

struct Alt {
  const char* text;
  int share;
};
struct Word {
  const char* flags;  // same letters as nova_tree: 1 picked, c purple, u
                      // orange, o numbered column, f focused, r rewritten
  int syllables;
  const char* text;
  int share;
  std::vector<Alt> alts;
};
struct Step {
  const char* name;
  int hold;     // ms
  int letters;  // syllables typed so far; -1 = all
  int cursor;   // syllable the caret is behind; -1 = end
  std::vector<Word> words;
};

const std::vector<const char*> kSyllables = {
    "yi",   "ge", "ren",  "dian", "bu",  "liao", "zhe", "bian", "de",
    "xiao", "ye", "qi",   "song", "jia", "dou",  "cou", "bu",   "dao"};

const Word kYi = {"0", 2, "一个", 97, {}};
Word Ren(const char* f) {
  return {f, 1, "人", 38, {{"认", 47}, {"任", 12}, {"仁", 3}}};
}
Word Dian(const char* f) {
  return {f, 1, "点", 34, {{"电", 41}, {"店", 17}, {"典", 5}}};
}
const Word kLiao = {"0c", 2, "不了", 44, {{"不料", 46}, {"部料", 1}}};
const Word kBian = {"0c", 2, "这边", 40, {{"这便", 45}, {"折边", 9}}};
const Word kDe = {"0", 1, "的", 98, {}};
const Word kYe = {"0", 2, "宵夜", 95, {}};
const Word kJia = {"0", 3, "起送价", 93, {}};
const Word kDou = {"0", 1, "都", 91, {}};
const Word kDao = {"0", 3, "凑不到", 94, {}};

std::vector<Step> Steps() {
  std::vector<Step> s;
  auto add = [&](const char* name, int hold, int letters, std::vector<Word> w,
                 int cursor = -1) {
    s.push_back({name, hold, letters, cursor, std::move(w)});
  };
  add("", 240, 1, {{"0o", 1, "一", 71, {{"以", 14}, {"已", 9}}}});
  add("", 260, 2, {kYi});
  add("", 420, 3, {kYi, {"0uo", 1, "人", 38, {{"认", 47}, {"任", 12}}}});
  add("", 260, 4,
      {kYi, {"0uo", 1, "人", 38, {{"认", 47}, {"任", 12}}}, Dian("0u")});
  add("early", 420, 5,
      {kYi, Ren("0co"), {"0u", 2, "点不", 52, {{"店不", 21}, {"电部", 8}}}});
  add("", 300, 6, {kYi, Ren("0co"), Dian("0c"), kLiao});
  add("", 260, 7, {kYi, Ren("0co"), Dian("0c"), kLiao, {"0", 1, "这", 96, {}}});
  add("", 300, 8, {kYi, Ren("0co"), Dian("0c"), kLiao, kBian});
  add("", 240, 9, {kYi, Ren("0co"), Dian("0c"), kLiao, kBian, kDe});
  add("", 220, 10,
      {kYi, Ren("0co"), Dian("0c"), kLiao, kBian, kDe, {"0", 1, "小", 88, {}}});
  add("", 280, 11, {kYi, Ren("0co"), Dian("0c"), kLiao, kBian, kDe, kYe});
  add("", 560, 14, {kYi, Ren("0co"), Dian("0c"), kLiao, kBian, kDe, kYe, kJia});
  add("", 240, 15,
      {kYi, Ren("0co"), Dian("0c"), kLiao, kBian, kDe, kYe, kJia, kDou});
  add("full", 1500, 18,
      {kYi, Ren("0co"), Dian("0c"), kLiao, kBian, kDe, kYe, kJia, kDou, kDao});
  add("focus", 1300, 18,
      {kYi, Ren("0c"), Dian("0c"),
       {"0fcp1/3", 2, "不了", 44,
        {{"不料", 46}, {"部", 30}, {"不", 28}, {"布料", 6}, {"补料", 2},
         {"步", 1}}},
       kBian, kDe, kYe, kJia, kDou, kDao},
      6);
  add("picked", 1500, 18,
      {kYi, {"1", 1, "认", -1, {}}, {"0co", 1, "店", 17, {{"电", 41}, {"点", 34}}},
       {"0u", 2, "不料", 46, {{"不了", 44}}}, kBian, kDe, kYe, kJia, kDou, kDao});
  add("", 900, 18,
      {kYi, Ren("1"), {"0", 1, "点", 34, {}}, {"0", 2, "不了", 44, {}},
       {"0", 2, "这边", 40, {}}, kDe, kYe, kJia, kDou, kDao});
  return s;
}

// Owns the strings a NovaUIContent points into.
struct Scene {
  NovaUITree* tree = nullptr;
  std::string letters;
  std::vector<int> breaks;
  NovaUIContent c{};

  explicit Scene(const Step& step) {
    std::vector<int> at = {0};
    for (const char* s : kSyllables)
      at.push_back(at.back() + (int)strlen(s));
    const int typed = step.letters < 0 ? (int)kSyllables.size() : step.letters;
    for (int i = 0; i < typed; i++) {
      letters += kSyllables[i];
      if (i)
        breaks.push_back(at[i]);
    }
    std::string text;
    int syllable = 0;
    auto choice = [](const char* t, int share) {
      return std::string(t) + "\x1f" + (share >= 0 ? std::to_string(share) : "");
    };
    for (const Word& w : step.words) {
      const int from = at[syllable], to = at[syllable + w.syllables];
      text += std::string(w.flags) + "\t" + std::to_string(from) + "\t" +
              std::to_string(to) + "\tk\t" + choice(w.text, w.share);
      for (const Alt& a : w.alts)
        text += "\t" + choice(a.text, a.share);
      text += "\n";
      syllable += w.syllables;
    }
    tree = nova_ui_tree_parse(text.c_str());
    c.blocks = nova_ui_tree_blocks(tree, &c.block_count);
    c.letters = letters.c_str();
    c.letter_breaks = breaks.data();
    c.letter_break_count = (int)breaks.size();
    c.cursor = step.cursor < 0 ? (int)letters.size() : at[step.cursor];
    c.preedit = "";
  }
  ~Scene() { nova_ui_tree_free(tree); }
};

struct Canvas {
  ComPtr<ID2D1Factory> d2d;
  ComPtr<IDWriteFactory> dw;
  ComPtr<IWICImagingFactory> wic;
  bool Init() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(dw.GetAddressOf()));
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&wic));
    return d2d && dw && wic;
  }
  // Paints with the panel's window origin at (x, y) physical pixels.
  ComPtr<IWICBitmap> Draw(const NovaRenderer& r,
                          UINT w,
                          UINT h,
                          float x,
                          float y,
                          float scale,
                          float gray) {
    ComPtr<IWICBitmap> bmp;
    wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                      &bmp);
    ComPtr<ID2D1RenderTarget> rt;
    const auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (!bmp || FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt)))
      return nullptr;
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(gray, gray, gray, 1));
    rt->SetTransform(D2D1::Matrix3x2F::Translation(x, y));
    r.Paint(rt.Get(), scale, -1);
    return SUCCEEDED(rt->EndDraw()) ? bmp : nullptr;
  }
  bool Save(IWICBitmap* bmp, const std::wstring& path) {
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
    UINT w, h;
    bmp->GetSize(&w, &h);
    return SUCCEEDED(wic->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(path.c_str(),
                                                    GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr,
                                        &enc)) &&
           SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
           SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->SetSize(w, h)) &&
           SUCCEEDED(frame->SetPixelFormat(&fmt)) &&
           SUCCEEDED(frame->WriteSource(bmp, nullptr)) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
  }
};

std::string Utf8(const wchar_t* w) {
  char buf[1024] = "";
  WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof(buf), nullptr, nullptr);
  return buf;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  Canvas canvas;
  if (argc < 4 || !canvas.Init()) {
    fprintf(stderr, "usage: nova_tree_demo stills|video <out> <theme.yaml>\n");
    return 2;
  }
  const std::wstring mode = argv[1], out = argv[2];
  NovaRenderer::Clock = [] { return g_now; };
  NovaRenderer::Style style;
  style.theme.reset(nova_ui_theme_load(Utf8(argv[3]).c_str()),
                    nova_ui_theme_free);
  if (!style.theme || *nova_ui_theme_problems(style.theme.get())) {
    fprintf(stderr, "theme: %s\n",
            style.theme ? nova_ui_theme_problems(style.theme.get()) : "?");
    return 1;
  }
  style.animate = mode == L"video";
  const bool light =
      std::string(nova_ui_theme_get(style.theme.get(), "appearance")) ==
      "light";
  const float gray = light ? 0.93f : 0.07f;
  const float scale = argc > 4 ? (float)_wtof(argv[4]) : 2.0f;
  const auto steps = Steps();
  const float pad = 16 * scale;

  if (mode == L"stills") {
    CreateDirectoryW(out.c_str(), nullptr);
    struct Variant {
      const wchar_t* tag;
      double width;
      bool up;
    };
    for (const Step& step : steps) {
      if (!*step.name)
        continue;
      for (const Variant& v : {Variant{L"", 1200, false},
                               Variant{L"_up", 1200, true},
                               Variant{L"_narrow", 360, false}}) {
        Scene scene(step);
        NovaRenderer r;
        if (!r.BuildContent(canvas.dw.Get(), &scene.c, style, v.width, v.up))
          return 1;
        auto bmp = canvas.Draw(r, UINT(r.width() * scale + pad * 2),
                               UINT(r.height() * scale + pad * 2), pad, pad,
                               scale, gray);
        const std::string name = step.name;
        if (!bmp || !canvas.Save(bmp.Get(), out + L"\\" +
                                                std::wstring(name.begin(),
                                                             name.end()) +
                                                v.tag + L".png"))
          return 1;
        printf("%s%ls %.0fx%.0f\n", step.name, v.tag, r.width(), r.height());
      }
    }
    return 0;
  }

  const double fps = argc > 5 ? _wtof(argv[5]) : 60;
  if (!(fps >= 1 && fps <= 240)) {
    fprintf(stderr, "fps: 1 to 240\n");
    return 2;
  }
  const bool up = argc > 6;
  // The window rectangle of every frame decides how large the video must be.
  double max_w = 0, max_h = 0;
  for (const Step& step : steps) {
    Scene scene(step);
    NovaRenderer r;
    r.BuildContent(canvas.dw.Get(), &scene.c, style, 1200, up);
    max_w = std::max(max_w, r.width());
    max_h = std::max(max_h, r.height());
  }
  const UINT w = (UINT(max_w * scale + pad * 2) + 1) & ~1u;
  const UINT h = (UINT(max_h * scale + pad * 2) + 1) & ~1u;
  FILE* file = _wfopen(out.c_str(), L"wb");
  if (!file)
    return 1;
  NovaRenderer r;
  std::unique_ptr<Scene> scene;
  std::vector<BYTE> pixels(size_t(w) * h * 4);
  int frames = 0;
  double next = g_now;
  for (const Step& step : steps) {
    auto fresh = std::make_unique<Scene>(step);
    r.BuildContent(canvas.dw.Get(), &fresh->c, style, 1200, up);
    scene = std::move(fresh);
    next += step.hold;
    for (; g_now < next; g_now += 1000 / fps, frames++) {
      if (!r.Animating())
        r.SettleTransition();
      // Bottom edge fixed when the panel sits above the caret.
      const float y = up ? float(h - pad - r.height() * scale) : pad;
      auto bmp = canvas.Draw(r, w, h, pad, y, scale, gray);
      if (!bmp || FAILED(bmp->CopyPixels(nullptr, w * 4, (UINT)pixels.size(),
                                         pixels.data())))
        return 1;
      if (fwrite(pixels.data(), 1, pixels.size(), file) != pixels.size())
        return 1;
    }
  }
  fclose(file);
  printf("%ux%u %d frames\n", w, h, frames);
  return 0;
}
