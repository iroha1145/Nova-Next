// 候选面板的过渡动画：把前后两次排版按 key 对上，算出中间每一帧该画什么。C API 见 nova_ui.h 的「过渡动画」一节。
// 只处理显示列表，不碰窗口、定时器和字体，所以各端共用，也能不开窗口直接测。
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

#include "../include/nova_ui.h"

namespace {

// 先快后慢：打字时新词要马上看得清，不能拖。
double Ease(double t) {
  const double left = 1 - std::min(std::max(t, 0.0), 1.0);
  return 1 - left * left * left * left;
}

double Mix(double a, double b, double t) { return a + (b - a) * t; }

NovaUIRect Mix(const NovaUIRect& a, const NovaUIRect& b, double t) {
  return {Mix(a.x, b.x, t), Mix(a.y, b.y, t), Mix(a.width, b.width, t), Mix(a.height, b.height, t)};
}

// 底板往外长的边一步到位，往里收的边慢慢收：内容任何时候都不会露在底板外面。
NovaUIRect GrowFirst(const NovaUIRect& a, const NovaUIRect& b) {
  const double x = std::min(a.x, b.x), y = std::min(a.y, b.y);
  return {x, y, std::max(a.x + a.width, b.x + b.width) - x, std::max(a.y + a.height, b.y + b.height) - y};
}

// 过渡中的颜色只记两头。中途目标没变或者又变回去，就从当前的混合比例接着走；
// 换成第三种颜色时，从更接近的那一头重新开始。
template <typename T>
void MixColor(const T& from, T* to, double t) {
  if (from.color == to->color) {
    to->mix_color = from.mix_color;
    to->mix = from.mix * (1 - t);
  } else if (from.mix > 0 && from.mix_color == to->color) {
    to->mix_color = from.color;
    to->mix = (1 - from.mix) * (1 - t);
  } else {
    to->mix_color = from.mix > 0.5 ? from.mix_color : from.color;
    to->mix = 1 - t;
  }
}

NovaUIBox Between(const NovaUIBox& a, const NovaUIBox& b, double t) {
  NovaUIBox r = b;
  r.rect = Mix(a.rect, b.rect, t);
  r.radius = Mix(a.radius, b.radius, t);
  r.fade = Mix(a.fade, b.fade, t);
  MixColor(a, &r, t);
  return r;
}

NovaUIRun Between(const NovaUIRun& a, const NovaUIRun& b, double t) {
  NovaUIRun r = b;
  r.x = Mix(a.x, b.x, t);
  r.baseline = Mix(a.baseline, b.baseline, t);
  r.fade = Mix(a.fade, b.fade, t);
  MixColor(a, &r, t);
  return r;
}

NovaUIRibbon Between(const NovaUIRibbon& a, const NovaUIRibbon& b, double t) {
  NovaUIRibbon r = b;
  r.x0 = Mix(a.x0, b.x0, t);
  r.y0 = Mix(a.y0, b.y0, t);
  r.x1 = Mix(a.x1, b.x1, t);
  r.y1 = Mix(a.y1, b.y1, t);
  r.width = Mix(a.width, b.width, t);
  r.fade = Mix(a.fade, b.fade, t);
  return r;
}

void Shift(NovaUIBox* box, double dy) { box->rect.y += dy; }
void Shift(NovaUIRun* run, double dy) { run->baseline += dy; }
void Shift(NovaUIRibbon* ribbon, double dy) {
  ribbon->y0 += dy;
  ribbon->y1 += dy;
}

// 旧排版的字符串随旧排版一起释放，淡出的文字要自己留一份。
void Keep(NovaUIRun* run, std::string* text) {
  *text = run->text ? run->text : "";
}
template <typename T>
void Keep(T*, std::string*) {}
void Point(NovaUIRun* run, const std::string& text) { run->text = text.c_str(); }
template <typename T>
void Point(T*, const std::string&) {}

template <typename T>
class List {
 public:
  void Clear() {
    leaving_.clear();
    staying_.clear();
    frame_.clear();
    fading_ = 0;
  }

  void Jump(const T* items, int count) {
    Clear();
    for (int i = 0; i < count; i++) staying_.push_back({items[i], items[i], {}});
  }

  // 先调 Frame(now) 得到旧画面，再换目标。
  void Retarget(const T* items, int count, double dy) {
    std::vector<Track> old;
    old.reserve(frame_.size());
    // 还在场的排在前面：文字一样的两项，新画面先接还在场的，再接正在淡出的。
    for (size_t i = 0; i < frame_.size(); i++) {
      T item = frame_[(i + fading_) % frame_.size()];
      if (!item.key || item.fade >= 0.98) continue;
      Track track{item, item, {}};
      Keep(&item, &track.text);
      Shift(&track.from, dy);
      old.push_back(std::move(track));
    }
    // 同一个词的备选里偶尔有两项文字一样，key 也就一样：按出现的先后一一对上。
    std::unordered_map<unsigned long long, std::vector<size_t>> index;
    for (size_t i = old.size(); i-- > 0;) index[old[i].from.key].push_back(i);
    std::vector<bool> used(old.size(), false);

    staying_.clear();
    for (int i = 0; i < count; i++) {
      Track track{items[i], items[i], {}};
      if (items[i].key) {
        const auto found = index.find(items[i].key);
        if (found != index.end() && !found->second.empty()) {
          used[found->second.back()] = true;
          track.from = old[found->second.back()].from;
          found->second.pop_back();
        } else {
          track.from.fade = 1;
        }
      }
      staying_.push_back(std::move(track));
    }
    leaving_.clear();
    for (size_t i = 0; i < old.size(); i++) {
      if (used[i]) continue;
      Track track = std::move(old[i]);
      track.to = track.from;
      track.to.fade = 1;
      leaving_.push_back(std::move(track));
    }
  }

  // t 是缓动后的进度。淡出的在下面，新的在上面。
  const std::vector<T>& Frame(double t) {
    frame_.clear();
    if (t < 1) {
      for (Track& track : leaving_) {
        T item = Between(track.from, track.to, t);
        Point(&item, track.text);
        frame_.push_back(item);
      }
    }
    fading_ = frame_.size();
    for (const Track& track : staying_) frame_.push_back(t < 1 && track.to.key ? Between(track.from, track.to, t) : track.to);
    return frame_;
  }

 private:
  struct Track {
    T from, to;
    std::string text;
  };
  std::vector<Track> leaving_, staying_;
  std::vector<T> frame_;
  size_t fading_ = 0;  // frame_ 开头有几项正在淡出
};

template <typename T>
bool AnyKey(const T* items, int count) {
  return std::any_of(items, items + count, [](const T& item) { return item.key != 0; });
}

}  // namespace

struct NovaUITween {
  bool has = false;  // 有没有上一次的画面
  double start = 0, duration = 0;
  // 画面占的范围，和底板一样往外长一步到位、往里慢慢收。窗口按 area_from 留大小，连着打字时
  // 每次都从收到一半的地方接着算，不会一直撑着打过的最大尺寸挡住下面的点击。
  NovaUIRect area_from{}, area_to{};
  bool has_backdrop = false;
  NovaUIRect backdrop_from{}, backdrop_to{}, backdrop{};
  List<NovaUIBox> links, boxes;
  List<NovaUIRibbon> ribbons;
  List<NovaUIRun> runs;
  NovaUILayoutView target{}, view{};

  double Progress(double now) const {
    if (duration <= 0 || now >= start + duration) return 1;
    return Ease((now - start) / duration);
  }

  void Render(double now) {
    const double t = Progress(now);
    view = target;
    const auto& l = links.Frame(t);
    const auto& r = ribbons.Frame(t);
    const auto& b = boxes.Frame(t);
    const auto& s = runs.Frame(t);
    view.links = l.data();
    view.link_count = static_cast<int>(l.size());
    view.ribbons = r.data();
    view.ribbon_count = static_cast<int>(r.size());
    view.boxes = b.data();
    view.box_count = static_cast<int>(b.size());
    view.runs = s.data();
    view.run_count = static_cast<int>(s.size());
    backdrop = Mix(backdrop_from, backdrop_to, t);
  }
};

NovaUITween* nova_ui_tween_new(void) { return new NovaUITween(); }
void nova_ui_tween_free(NovaUITween* tween) { delete tween; }

void nova_ui_tween_reset(NovaUITween* tween) {
  if (tween) *tween = NovaUITween();
}

void nova_ui_tween_set(NovaUITween* tween, const NovaUILayoutView* target, const NovaUIRect* backdrop, int upward,
                       double now, double duration) {
  if (!tween || !target) return;
  NovaUITween& w = *tween;
  const bool keyed = AnyKey(target->boxes, target->box_count) || AnyKey(target->runs, target->run_count);
  const NovaUIRect ground = backdrop ? *backdrop : NovaUIRect{0, 0, 0, 0};
  const NovaUIRect area = {0, 0, target->width, target->height};
  if (!w.has || duration <= 0 || !keyed) {
    w.links.Jump(target->links, target->link_count);
    w.ribbons.Jump(target->ribbons, target->ribbon_count);
    w.boxes.Jump(target->boxes, target->box_count);
    w.runs.Jump(target->runs, target->run_count);
    w.duration = 0;
    w.backdrop_from = w.backdrop_to = w.backdrop = ground;
    w.area_from = area;
  } else {
    w.Render(now);
    // 坐标都从面板左上角算起；面板下边不动时，高度变了，旧画面要跟着平移才留在屏幕上原来的位置。
    const double dy = upward ? target->height - w.target.height : 0;
    w.links.Retarget(target->links, target->link_count, dy);
    w.ribbons.Retarget(target->ribbons, target->ribbon_count, dy);
    w.boxes.Retarget(target->boxes, target->box_count, dy);
    w.runs.Retarget(target->runs, target->run_count, dy);
    w.backdrop_from = w.has_backdrop ? w.backdrop : ground;
    if (w.has_backdrop) w.backdrop_from.y += dy;
    w.backdrop_from = GrowFirst(w.backdrop_from, ground);
    w.backdrop_to = ground;
    w.area_from = Mix(w.area_from, w.area_to, w.Progress(now));
    w.area_from.y += dy;
    w.area_from = GrowFirst(w.area_from, area);
    w.duration = duration;
  }
  w.area_to = area;
  w.start = now;
  w.has_backdrop = backdrop != nullptr;
  // 列表、状态消息没有 key，下一次也没有东西可以对上。
  w.has = keyed;
  w.target = *target;
}

const NovaUILayoutView* nova_ui_tween_view(NovaUITween* tween, double now) {
  tween->Render(now);
  return &tween->view;
}

int nova_ui_tween_backdrop(const NovaUITween* tween, NovaUIRect* rect) {
  if (!tween || !tween->has_backdrop) return 0;
  if (rect) *rect = tween->backdrop;
  return 1;
}

int nova_ui_tween_running(const NovaUITween* tween, double now) {
  return tween && tween->duration > 0 && now < tween->start + tween->duration ? 1 : 0;
}

void nova_ui_tween_extent(const NovaUITween* tween, double now, double* width, double* height) {
  const NovaUIRect& r = nova_ui_tween_running(tween, now) ? tween->area_from : tween->area_to;
  if (width) *width = r.width;
  if (height) *height = r.height;
}

double nova_ui_tween_left(const NovaUITween* tween, double now) { return tween ? 1 - tween->Progress(now) : 0; }
