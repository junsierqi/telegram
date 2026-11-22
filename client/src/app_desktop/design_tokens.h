#pragma once

// M125 + M135: design system tokens for the Qt Widgets desktop client.
//
// M125 introduced a flat constexpr palette for the light theme. M135 wraps
// every color/spacing token into a `Theme` struct, ships both `kLightTheme`
// and `kDarkTheme` constants, and exposes `active_theme()` so the stylesheet
// builder can switch by reading `TELEGRAM_LIKE_THEME=light|dark` (env var).
// The previous flat `k*` constants are kept as aliases pointing at the
// active theme's fields so existing call sites compile unchanged.

#include <QColor>
#include <QLinearGradient>
#include <QRect>
#include <QByteArray>
#include <array>
#include <algorithm>
#include <QString>
#include <cstdlib>
#include <cstring>

namespace telegram_like::client::app_desktop::design {

struct Theme {
    // App + container surfaces
    const char* app_background;
    const char* surface;
    const char* surface_muted;
    const char* chat_area;
    const char* border;
    const char* border_subtle;
    const char* border_input;
    const char* splitter;
    const char* selection_tint;
    const char* hover;

    // Brand + accents
    const char* primary;
    const char* primary_hover;
    const char* primary_disabled;
    const char* primary_ghost_hover;
    const char* secondary_header_tint;
    const char* in_chat_search_bg;

    // Text
    const char* text_primary;
    const char* text_secondary;
    const char* text_muted;
    const char* text_disabled;

    // Message bubbles (M137 will start using these for Telegram-style polish).
    // own_bubble_top + own_bubble_bottom drive the right-side gradient;
    // peer_bubble is the flat fill on the left.
    const char* own_bubble_top;
    const char* own_bubble_bottom;
    const char* own_bubble_text;
    const char* peer_bubble;
    const char* peer_bubble_text;
    const char* tick_unread;
    const char* tick_read;
};

// Native embedded palettes, pinned in assets/native/themes/theme-map.json.
// border/splitter composite shadowFg onto windowBg; disabled primary is a
// local 45% composite because the native palette has no disabled CTA fill.
inline constexpr Theme kLightTheme = {
    /* app_background         */ "#ffffff",
    /* surface                */ "#ffffff",
    /* surface_muted          */ "#f1f1f1",
    /* chat_area              */ "#dbddbb",
    /* border                 */ "#e7e7e7",
    /* border_subtle          */ "#f1f1f1",
    /* border_input           */ "#e0e0e0",
    /* splitter               */ "#e7e7e7",
    /* selection_tint         */ "#419fd9",
    /* hover                  */ "#f1f1f1",
    /* primary                */ "#40a7e3",
    /* primary_hover          */ "#39a5db",
    /* primary_disabled       */ "#a9d7f2",
    /* primary_ghost_hover    */ "#e3f1fa",
    /* secondary_header_tint  */ "#ffffff",
    /* in_chat_search_bg      */ "#f1f1f1",
    /* text_primary           */ "#000000",
    /* text_secondary         */ "#999999",
    /* text_muted             */ "#999999",
    /* text_disabled          */ "#cccccc",
    /* own_bubble_top         */ "#effdde",
    /* own_bubble_bottom      */ "#effdde",
    /* own_bubble_text        */ "#000000",
    /* peer_bubble            */ "#ffffff",
    /* peer_bubble_text       */ "#000000",
    /* tick_unread            */ "#6db566",
    /* tick_read              */ "#6db566",
};

inline constexpr Theme kDayTheme = {
    /* app_background         */ "#ffffff",
    /* surface                */ "#ffffff",
    /* surface_muted          */ "#f1f1f1",
    /* chat_area              */ "#74b4e0",
    /* border                 */ "#e7e7e7",
    /* border_subtle          */ "#f1f1f1",
    /* border_input           */ "#e0e0e0",
    /* splitter               */ "#e7e7e7",
    /* selection_tint         */ "#419fd9",
    /* hover                  */ "#f1f1f1",
    /* primary                */ "#40a7e3",
    /* primary_hover          */ "#39a5db",
    /* primary_disabled       */ "#a9d7f2",
    /* primary_ghost_hover    */ "#e3f1fa",
    /* secondary_header_tint  */ "#ffffff",
    /* in_chat_search_bg      */ "#f1f1f1",
    /* text_primary           */ "#000000",
    /* text_secondary         */ "#999999",
    /* text_muted             */ "#999999",
    /* text_disabled          */ "#cccccc",
    /* own_bubble_top         */ "#def1fd",
    /* own_bubble_bottom      */ "#def1fd",
    /* own_bubble_text        */ "#000000",
    /* peer_bubble            */ "#ffffff",
    /* peer_bubble_text       */ "#000000",
    /* tick_unread            */ "#86a8c2",
    /* tick_read              */ "#86a8c2",
};

inline constexpr Theme kDarkTheme = {
    /* app_background         */ "#17212b",
    /* surface                */ "#17212b",
    /* surface_muted          */ "#232e3c",
    /* chat_area              */ "#0e1621",
    /* border                 */ "#111921",
    /* border_subtle          */ "#232e3c",
    /* border_input           */ "#313c49",
    /* splitter               */ "#111921",
    /* selection_tint         */ "#2b5278",
    /* hover                  */ "#232e3c",
    /* primary                */ "#2f6ea5",
    /* primary_hover          */ "#3476ab",
    /* primary_disabled       */ "#224462",
    /* primary_ghost_hover    */ "#1d2a39",
    /* secondary_header_tint  */ "#17212b",
    /* in_chat_search_bg      */ "#242f3d",
    /* text_primary           */ "#f5f5f5",
    /* text_secondary         */ "#708499",
    /* text_muted             */ "#708499",
    /* text_disabled          */ "#3d4e5c",
    /* own_bubble_top         */ "#2b5278",
    /* own_bubble_bottom      */ "#2b5278",
    /* own_bubble_text        */ "#e4ecf2",
    /* peer_bubble            */ "#182533",
    /* peer_bubble_text       */ "#f5f5f5",
    /* tick_unread            */ "#7da8d3",
    /* tick_read              */ "#7da8d3",
};

inline constexpr Theme kNightTheme = {
    /* app_background         */ "#282e33",
    /* surface                */ "#282e33",
    /* surface_muted          */ "#313b43",
    /* chat_area              */ "#18191d",
    /* border                 */ "#242a2e",
    /* border_subtle          */ "#313b43",
    /* border_input           */ "#6f6f6f",
    /* splitter               */ "#242a2e",
    /* selection_tint         */ "#009687",
    /* hover                  */ "#313b43",
    /* primary                */ "#2da192",
    /* primary_hover          */ "#32a898",
    /* primary_disabled       */ "#2a625e",
    /* primary_ghost_hover    */ "#313b43",
    /* secondary_header_tint  */ "#282e33",
    /* in_chat_search_bg      */ "#3d444b",
    /* text_primary           */ "#f5f5f5",
    /* text_secondary         */ "#82868a",
    /* text_muted             */ "#82868a",
    /* text_disabled          */ "#737373",
    /* own_bubble_top         */ "#2a2f33",
    /* own_bubble_bottom      */ "#2a2f33",
    /* own_bubble_text        */ "#e4ecf2",
    /* peer_bubble            */ "#33393f",
    /* peer_bubble_text       */ "#f5f5f5",
    /* tick_unread            */ "#737f87",
    /* tick_read              */ "#737f87",
};

enum class ThemeVariant { Classic, Day, Tinted, Night };
namespace detail {
    inline const Theme*& theme_cache_ref() { static const Theme* cached=nullptr; return cached; }
}
inline const Theme& base_theme() {
    auto& cached=detail::theme_cache_ref();
    if(!cached) { const char* raw=std::getenv("TELEGRAM_LIKE_THEME"); cached=raw && QString::fromUtf8(raw).compare("dark",Qt::CaseInsensitive)==0 ? &kDarkTheme : &kLightTheme; }
    return *cached;
}
inline ThemeVariant active_theme_variant() {
    const auto* t=&base_theme();
    return t==&kDayTheme ? ThemeVariant::Day : t==&kDarkTheme ? ThemeVariant::Tinted : t==&kNightTheme ? ThemeVariant::Night : ThemeVariant::Classic;
}
inline void set_active_theme(ThemeVariant variant) {
    detail::theme_cache_ref()=variant==ThemeVariant::Day ? &kDayTheme : variant==ThemeVariant::Tinted ? &kDarkTheme : variant==ThemeVariant::Night ? &kNightTheme : &kLightTheme;
}
inline void set_active_theme(bool dark) { set_active_theme(dark ? ThemeVariant::Tinted : ThemeVariant::Classic); }
// HSV adaptation of lib_ui/style_palette_colorizer.cpp (pinned source,
// GPL-3.0-or-later). Scheme hue threshold and HSL lightness limits follow
// window_themes_embedded.cpp::ColorizerFrom. Neutral colors remain unchanged.
namespace detail {
    inline std::array<QColor,4> accents;
    inline unsigned accent_revision=0;
}
inline QColor theme_accent(ThemeVariant variant) { return detail::accents[static_cast<int>(variant)]; }
inline unsigned accent_revision() { return detail::accent_revision; }
inline void set_theme_accent(ThemeVariant variant,QColor color) {
    auto& current=detail::accents[static_cast<int>(variant)];
    if(current!=color) { current=color; ++detail::accent_revision; }
}
inline QColor colorize_theme_color(QColor color,ThemeVariant variant) {
    QColor target=theme_accent(variant); if(!target.isValid()) return color;
    const bool dark=variant==ThemeVariant::Tinted || variant==ThemeVariant::Night;
    const int lightness=std::clamp(target.lightness(),dark ? 64 : 0,dark ? 255 : 160);
    if(lightness!=target.lightness()) target=QColor::fromHsl(target.hslHue(),target.hslSaturation(),lightness);
    const QColor base(variant==ThemeVariant::Tinted ? "#5288c1" : variant==ThemeVariant::Night ? "#3fc1b0" : "#40a7e3");
    int h,s,v,bh,bs,bv,th,ts,tv;
    color.getHsv(&h,&s,&v); base.getHsv(&bh,&bs,&bv); target.getHsv(&th,&ts,&tv);
    if(std::abs(h-bh)>=15) return color;
    const int saturation=s>bs && ts>bs ? (ts*(255-bs)+(s-bs)*(255-ts))/(255-bs)
        : s!=bs && bs!=0 ? s*ts/bs : ts;
    const int value=v>bv ? (tv*(255-bv)+(v-bv)*(255-tv))/(255-bv) : v<bv ? v*tv/bv : tv;
    return QColor::fromHsv((h+th-bh+360)%360,saturation,value,color.alpha());
}
inline const Theme& active_theme() {
    const auto& base=base_theme(); const auto variant=active_theme_variant();
    if(!theme_accent(variant).isValid()) return base;
    struct Cache { unsigned revision=~0u; Theme theme{}; std::array<QByteArray,27> values; };
    static std::array<Cache,4> caches;
    auto& cache=caches[static_cast<int>(variant)];
    if(cache.revision!=accent_revision()) {
        cache.theme=base;
        cache.values[0]=colorize_theme_color(QColor(base.app_background),variant).name().toUtf8(); cache.theme.app_background=cache.values[0].constData();
        cache.values[1]=colorize_theme_color(QColor(base.surface),variant).name().toUtf8(); cache.theme.surface=cache.values[1].constData();
        cache.values[2]=colorize_theme_color(QColor(base.surface_muted),variant).name().toUtf8(); cache.theme.surface_muted=cache.values[2].constData();
        cache.values[3]=colorize_theme_color(QColor(base.chat_area),variant).name().toUtf8(); cache.theme.chat_area=cache.values[3].constData();
        cache.values[4]=colorize_theme_color(QColor(base.border),variant).name().toUtf8(); cache.theme.border=cache.values[4].constData();
        cache.values[5]=colorize_theme_color(QColor(base.border_subtle),variant).name().toUtf8(); cache.theme.border_subtle=cache.values[5].constData();
        cache.values[6]=colorize_theme_color(QColor(base.border_input),variant).name().toUtf8(); cache.theme.border_input=cache.values[6].constData();
        cache.values[7]=colorize_theme_color(QColor(base.splitter),variant).name().toUtf8(); cache.theme.splitter=cache.values[7].constData();
        cache.values[8]=colorize_theme_color(QColor(base.selection_tint),variant).name().toUtf8(); cache.theme.selection_tint=cache.values[8].constData();
        cache.values[9]=colorize_theme_color(QColor(base.hover),variant).name().toUtf8(); cache.theme.hover=cache.values[9].constData();
        cache.values[10]=colorize_theme_color(QColor(base.primary),variant).name().toUtf8(); cache.theme.primary=cache.values[10].constData();
        cache.values[11]=colorize_theme_color(QColor(base.primary_hover),variant).name().toUtf8(); cache.theme.primary_hover=cache.values[11].constData();
        cache.values[12]=colorize_theme_color(QColor(base.primary_disabled),variant).name().toUtf8(); cache.theme.primary_disabled=cache.values[12].constData();
        cache.values[13]=colorize_theme_color(QColor(base.primary_ghost_hover),variant).name().toUtf8(); cache.theme.primary_ghost_hover=cache.values[13].constData();
        cache.values[14]=colorize_theme_color(QColor(base.secondary_header_tint),variant).name().toUtf8(); cache.theme.secondary_header_tint=cache.values[14].constData();
        cache.values[15]=colorize_theme_color(QColor(base.in_chat_search_bg),variant).name().toUtf8(); cache.theme.in_chat_search_bg=cache.values[15].constData();
        cache.values[16]=colorize_theme_color(QColor(base.text_primary),variant).name().toUtf8(); cache.theme.text_primary=cache.values[16].constData();
        cache.values[17]=colorize_theme_color(QColor(base.text_secondary),variant).name().toUtf8(); cache.theme.text_secondary=cache.values[17].constData();
        cache.values[18]=colorize_theme_color(QColor(base.text_muted),variant).name().toUtf8(); cache.theme.text_muted=cache.values[18].constData();
        cache.values[19]=colorize_theme_color(QColor(base.text_disabled),variant).name().toUtf8(); cache.theme.text_disabled=cache.values[19].constData();
        cache.values[20]=colorize_theme_color(QColor(base.own_bubble_top),variant).name().toUtf8(); cache.theme.own_bubble_top=cache.values[20].constData();
        cache.values[21]=colorize_theme_color(QColor(base.own_bubble_bottom),variant).name().toUtf8(); cache.theme.own_bubble_bottom=cache.values[21].constData();
        cache.values[22]=colorize_theme_color(QColor(base.own_bubble_text),variant).name().toUtf8(); cache.theme.own_bubble_text=cache.values[22].constData();
        cache.values[23]=colorize_theme_color(QColor(base.peer_bubble),variant).name().toUtf8(); cache.theme.peer_bubble=cache.values[23].constData();
        cache.values[24]=colorize_theme_color(QColor(base.peer_bubble_text),variant).name().toUtf8(); cache.theme.peer_bubble_text=cache.values[24].constData();
        cache.values[25]=colorize_theme_color(QColor(base.tick_unread),variant).name().toUtf8(); cache.theme.tick_unread=cache.values[25].constData();
        cache.values[26]=colorize_theme_color(QColor(base.tick_read),variant).name().toUtf8(); cache.theme.tick_read=cache.values[26].constData();
        cache.revision=accent_revision();
    }
    return cache.theme;
}
inline bool is_dark_theme() { return active_theme_variant()==ThemeVariant::Tinted || active_theme_variant()==ThemeVariant::Night; }
inline QString theme_name(ThemeVariant variant) { return variant==ThemeVariant::Day ? "Day" : variant==ThemeVariant::Tinted ? "Tinted" : variant==ThemeVariant::Night ? "Night" : "Classic"; }
inline ThemeVariant theme_variant(const QString& name) { return name=="Day" ? ThemeVariant::Day : name=="Tinted" ? ThemeVariant::Tinted : name=="Night" ? ThemeVariant::Night : ThemeVariant::Classic; }
struct NativeSettingsColors { const char* body; const char* active_text; const char* header_icon; const char* muted_icon; const char* divider; const char* own_meta; const char* peer_meta; const char* checkbox_active; const char* checkbox_border; };
inline const NativeSettingsColors& native_settings_colors() {
    static constexpr NativeSettingsColors colors[] = {
        { "#222222", "#168acd", "#999999", "#999999", "#f1f1f1", "#6db566", "#a0acb6", "#40a7e3", "#b3b3b3" },
        { "#222222", "#168acd", "#999999", "#999999", "#f1f1f1", "#86a8c2", "#a0acb6", "#40a7e3", "#b3b3b3" },
        { "#e9e8e8", "#6ab3f3", "#737e87", "#6c7883", "#232e3c", "#7da8d3", "#6d7f8f", "#5288c1", "#4f6276" },
        { "#e9e8e8", "#4be1c3", "#666666", "#808080", "#313b43", "#737f87", "#828d94", "#3fc1b0", "#6c6c6c" },
    };
    const auto variant=active_theme_variant(); const auto& base=colors[static_cast<int>(variant)];
    if(!theme_accent(variant).isValid()) return base;
    struct Cache { unsigned revision=~0u; NativeSettingsColors colors{}; std::array<QByteArray,9> values; };
    static std::array<Cache,4> caches; auto& cache=caches[static_cast<int>(variant)];
    if(cache.revision!=accent_revision()) {
        cache.values[0]=colorize_theme_color(QColor(base.body),variant).name().toUtf8(); cache.colors.body=cache.values[0].constData();
        cache.values[1]=colorize_theme_color(QColor(base.active_text),variant).name().toUtf8(); cache.colors.active_text=cache.values[1].constData();
        cache.values[2]=colorize_theme_color(QColor(base.header_icon),variant).name().toUtf8(); cache.colors.header_icon=cache.values[2].constData();
        cache.values[3]=colorize_theme_color(QColor(base.muted_icon),variant).name().toUtf8(); cache.colors.muted_icon=cache.values[3].constData();
        cache.values[4]=colorize_theme_color(QColor(base.divider),variant).name().toUtf8(); cache.colors.divider=cache.values[4].constData();
        cache.values[5]=colorize_theme_color(QColor(base.own_meta),variant).name().toUtf8(); cache.colors.own_meta=cache.values[5].constData();
        cache.values[6]=colorize_theme_color(QColor(base.peer_meta),variant).name().toUtf8(); cache.colors.peer_meta=cache.values[6].constData();
        cache.values[7]=colorize_theme_color(QColor(base.checkbox_active),variant).name().toUtf8(); cache.colors.checkbox_active=cache.values[7].constData();
        cache.values[8]=colorize_theme_color(QColor(base.checkbox_border),variant).name().toUtf8(); cache.colors.checkbox_border=cache.values[8].constData();
        cache.revision=accent_revision();
    }
    return cache.colors;
}

// ---- backwards-compat aliases for M125 callers ----
//
// Existing code uses `dt::kAppBackground` etc. as constexpr `const char*`.
// Legacy aliases capture the initial theme only. Live surfaces must read
// active_theme() on each refresh.
#define TELEGRAM_LIKE_THEME_ALIAS(name) \
    inline const char* k##name = base_theme().name;

TELEGRAM_LIKE_THEME_ALIAS(app_background)
TELEGRAM_LIKE_THEME_ALIAS(surface)
TELEGRAM_LIKE_THEME_ALIAS(surface_muted)
TELEGRAM_LIKE_THEME_ALIAS(chat_area)
TELEGRAM_LIKE_THEME_ALIAS(border)
TELEGRAM_LIKE_THEME_ALIAS(border_subtle)
TELEGRAM_LIKE_THEME_ALIAS(border_input)
TELEGRAM_LIKE_THEME_ALIAS(splitter)
TELEGRAM_LIKE_THEME_ALIAS(selection_tint)
TELEGRAM_LIKE_THEME_ALIAS(hover)
TELEGRAM_LIKE_THEME_ALIAS(primary)
TELEGRAM_LIKE_THEME_ALIAS(primary_hover)
TELEGRAM_LIKE_THEME_ALIAS(primary_disabled)
TELEGRAM_LIKE_THEME_ALIAS(primary_ghost_hover)
TELEGRAM_LIKE_THEME_ALIAS(secondary_header_tint)
TELEGRAM_LIKE_THEME_ALIAS(in_chat_search_bg)
TELEGRAM_LIKE_THEME_ALIAS(text_primary)
TELEGRAM_LIKE_THEME_ALIAS(text_secondary)
TELEGRAM_LIKE_THEME_ALIAS(text_muted)
TELEGRAM_LIKE_THEME_ALIAS(text_disabled)

// Pre-existing names in PascalCase (kAppBackground -> app_background) are
// what the existing call sites use; the alias macro above gives us
// `kapp_background` instead. Provide explicit camelCase aliases too so we
// don't have to rewrite every call site in this milestone. M137 (bubble
// polish) and later milestones can migrate gradually.
inline const char* kAppBackground       = base_theme().app_background;
inline const char* kSurface             = base_theme().surface;
inline const char* kSurfaceMuted        = base_theme().surface_muted;
inline const char* kChatArea            = base_theme().chat_area;
inline const char* kBorder              = base_theme().border;
inline const char* kBorderSubtle        = base_theme().border_subtle;
inline const char* kBorderInput         = base_theme().border_input;
inline const char* kSplitter            = base_theme().splitter;
inline const char* kSelectionTint       = base_theme().selection_tint;
inline const char* kHover               = base_theme().hover;
inline const char* kPrimary             = base_theme().primary;
inline const char* kPrimaryHover        = base_theme().primary_hover;
inline const char* kPrimaryDisabled     = base_theme().primary_disabled;
inline const char* kPrimaryGhostHover   = base_theme().primary_ghost_hover;
inline const char* kSecondaryHeaderTint = base_theme().secondary_header_tint;
inline const char* kInChatSearchBg      = base_theme().in_chat_search_bg;
inline const char* kTextPrimary         = base_theme().text_primary;
inline const char* kTextSecondary       = base_theme().text_secondary;
inline const char* kTextMuted           = base_theme().text_muted;
inline const char* kTextDisabled        = base_theme().text_disabled;

// Bubble tokens (M135 introduces; M137 starts using).
inline const char* kOwnBubbleTop        = base_theme().own_bubble_top;
inline const char* kOwnBubbleBottom     = base_theme().own_bubble_bottom;
inline const char* kOwnBubbleText       = base_theme().own_bubble_text;
inline const char* kPeerBubble          = base_theme().peer_bubble;
inline const char* kPeerBubbleText      = base_theme().peer_bubble_text;
inline const char* kTickUnread          = base_theme().tick_unread;
inline const char* kTickRead            = base_theme().tick_read;

// ---- avatar palette (deterministic per-seed selection) ----
inline const QColor kAvatarPalette[] = {
    QColor("#e17076"), QColor("#7bc862"), QColor("#65aadd"),
    QColor("#a695e7"), QColor("#ee7aae"), QColor("#6ec9cb"),
    QColor("#faa774"), QColor("#7d8ea0"),
};

// ---- typography ----
inline constexpr const char* kDialogsActiveBackground = "#419fd9";
constexpr const char* kFontStack = "'Open Sans','Segoe UI',sans-serif";
constexpr int kFontPxBase     = 13;
constexpr int kFontPxHeading  = 18;
constexpr int kFontPxLabel    = 11;
constexpr int kFontPxSubtitle = 11;

// ---- spacing / radius ----
constexpr int kRadiusSmall  = 6;
constexpr int kRadiusMedium = 8;
constexpr int kRadiusLarge  = 10;

// Native peer palette; custom string IDs use one stable mapping across views.
inline int native_peer_color_index(const QString& seed) {
    unsigned hash=0; for(const auto c:seed) hash=hash*31u+static_cast<unsigned>(c.unicode()); return hash%8;
}
inline QLinearGradient native_avatar_gradient(const QString& seed,const QRect& rectangle) {
    static constexpr const char* top[]={"#ff845e","#9ad164","#e5ca77","#5caffa","#b694f9","#ff8aac","#5bcbe3","#febb5b"};
    static constexpr const char* bottom[]={"#d45246","#46ba43","#e5ca77","#408acf","#6c61df","#d95574","#359ad4","#f68136"};
    const int index=native_peer_color_index(seed); QLinearGradient result(rectangle.left(),rectangle.top(),rectangle.left(),rectangle.top()+rectangle.height());
    result.setColorAt(0,QColor(top[index])); result.setColorAt(1,QColor(bottom[index])); return result;
}
inline QColor native_peer_name_color(const QString& seed) {
    static constexpr const char* values[4][8]={{"#c03d33","#4fad2d","#d09306","#168acd","#8544d6","#cd4073","#2996ad","#ce671b"},
        {"#c03d33","#4fad2d","#d09306","#168acd","#8544d6","#cd4073","#2996ad","#ce671b"},
        {"#fb6169","#85de85","#f3bc5c","#65bdf3","#b48bf2","#ff5694","#62d4e3","#faa357"},
        {"#ec7577","#86d67f","#e4c054","#68c7f3","#b383f3","#e16794","#57c9e0","#efb05d"}};
    const auto variant=active_theme_variant(); return colorize_theme_color(QColor(values[static_cast<int>(variant)][native_peer_color_index(seed)]),variant);
}

enum class NativeMessageColor { IncomingDate,OutgoingDate,OutgoingCheck,OutgoingSending,IncomingService,OutgoingService,IncomingReply,OutgoingReply,IncomingSending,Error };
inline QColor native_message_color(NativeMessageColor role) {
    static constexpr const char* values[4][10]={{"#a0acb6","#6db566","#57b84c","#98d292","#168acd","#45a32d","#37a1de","#5eb854","#a0adb5","#d14e4e"},
        {"#a0acb6","#86a8c2","#059de8","#9dc2d9","#168acd","#168acd","#37a1de","#059de8","#a0adb5","#d14e4e"},
        {"#6d7f8f","#7da8d3","#6bbfff","#70a4d2","#71bafa","#90caff","#429bdb","#65b9f4","#76838b","#ec3942"},
        {"#828d94","#737f87","#40e6c5","#9dfadd","#4be1c3","#60e5cb","#32ceb9","#32ceb9","#76838b","#f57474"}};
    const auto variant=active_theme_variant(); return colorize_theme_color(QColor(values[static_cast<int>(variant)][static_cast<int>(role)]),variant);
}

// Pinned chat.style/ChatStyle::imageStyle, source #rrggbbaa alpha order.
enum class NativeImageInfoColor { Foreground,Background,SelectedBackground };
inline QColor native_image_info_color(NativeImageInfoColor role) {
    static constexpr const char* values[4][3]={{"#ffffff","#00000054","#1c4a7187"},
        {"#ffffff","#00000054","#1c4a7187"},{"#fffffff2","#00000054","#204f7887"},
        {"#ffffff","#00000054","#1c706587"}};
    const auto variant=active_theme_variant(); const auto value=QString::fromLatin1(values[int(variant)][int(role)]);
    QColor result(value.left(7)); if(value.size()==9) result.setAlpha(value.mid(7,2).toInt(nullptr,16));
    return colorize_theme_color(result,variant);
}

// Pinned dialogs.style colors, including native selected and muted states.
enum class NativeDialogColor { Background,HoverBackground,ActiveBackground,Name,Date,DateHover,Text,TextHover,UnreadBackground,UnreadMutedBackground,UnreadMutedHoverBackground,UnreadForeground,UnreadActiveBackground,UnreadActiveForeground,UnreadMutedActiveBackground,Sent,Sending };
inline QColor native_dialog_typing_color(bool active,bool hovered,ThemeVariant variant=active_theme_variant()) {
    // dialogsTextFgService/Over/Active from the original four palettes.
    static constexpr const char* values[4][3]={
        {"#168acd","#168acd","#ffffff"},
        {"#168acd","#168acd","#ffffff"},
        {"#73b9f5","#73b9f5","#ffffff"},
        {"#ebebeb","#f0f0f0","#ffffff"}};
    return colorize_theme_color(QColor(values[static_cast<int>(variant)][active?2:hovered?1:0]),variant);
}
inline QColor native_dialog_color(NativeDialogColor role) {
    static constexpr const char* values[4][17]={{"#ffffff","#f1f1f1","#419fd9","#222222","#999999","#919191","#999999","#919191","#40a7e3","#bbbbbb","#bbbbbb","#ffffff","#ffffff","#419fd9","#c6e1f7","#5dc452","#c1c1c1"},
        {"#ffffff","#f1f1f1","#419fd9","#222222","#999999","#919191","#999999","#919191","#40a7e3","#bbbbbb","#bbbbbb","#ffffff","#ffffff","#419fd9","#c6e1f7","#2ca6e8","#c1c1c1"},
        {"#17212b","#202b36","#2b5278","#f5f5f5","#8696a8","#8495a9","#7f91a4","#91a3b5","#4082bc","#3e546a","#4d5762","#ffffff","#ffffff","#2a5378","#7aa3ca","#72bcfd","#647d96"},
        {"#282e33","#353c43","#009687","#f5f5f5","#6d727c","#6d727c","#8d939e","#a3a7ae","#05a091","#495159","#555e67","#ffffff","#ffffff","#039d8e","#cbf7e9","#20eeda","#727272"}};
    const auto variant=active_theme_variant();return colorize_theme_color(QColor(values[static_cast<int>(variant)][static_cast<int>(role)]),variant);
}

}  // namespace telegram_like::client::app_desktop::design
