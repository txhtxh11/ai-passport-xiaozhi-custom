#include "presentation/ui_xiaozhi.h"
#include "presentation/ui_theme.h"
#include "presentation/ui_official.h"
#include "xz_theme.h"
#include "presentation/ui_xiaozhi_theme.h"
#include <stdio.h>
#include <string.h>
#include "xiaozhi_volume_digits.inc"
#include "../../../../assets/installer/wechat_code.inc"

#ifndef PASSPORT_XIAOZHI_EN
#define PASSPORT_XIAOZHI_EN 0
#endif
#if PASSPORT_XIAOZHI_EN
#define XZ_T(en, zh) (en)
#else
#define XZ_T(en, zh) (zh)
#endif

static const lv_image_dsc_t install_wechat_code = {
  .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I1,
             .w = WECHAT_CODE_SIZE, .h = WECHAT_CODE_SIZE, .stride = WECHAT_CODE_SIZE / 8},
  .data_size = sizeof wechat_code, .data = wechat_code
};
enum { MENU_WIFI, MENU_VOLUME, MENU_CITYFM, MENU_INTERRUPT, MENU_AGENT, MENU_BRIGHTNESS, MENU_SLEEP,
       MENU_INSTALL, MENU_UPDATE, MENU_RETURN };
typedef struct {
  unsigned action;
  const char *label, *icon;
} setting_item_t;
static const setting_item_t settings_items[] = {
  {MENU_WIFI, XZ_T("Wi-Fi Setup", "重新配网"), LV_SYMBOL_WIFI},
  {MENU_VOLUME, XZ_T("Volume", "调整音量"), LV_SYMBOL_VOLUME_MAX},
  {MENU_CITYFM, XZ_T("City Radio", "城市之声"), LV_SYMBOL_AUDIO},
  {MENU_INTERRUPT, XZ_T("Interrupt", "打断方式"), LV_SYMBOL_PAUSE},
  {MENU_AGENT, XZ_T("Agent Setup", "智能体设置"), LV_SYMBOL_SETTINGS},
  {MENU_BRIGHTNESS, XZ_T("Brightness", "屏幕亮度"), LV_SYMBOL_EYE_OPEN},
  {MENU_SLEEP, XZ_T("Auto Sleep", "休眠时间"), LV_SYMBOL_POWER},
#if XZ_INSTALLER_ENTRY_ENABLED
  {MENU_INSTALL, XZ_T("Switch Play", "小程序/App 装玩法"), LV_SYMBOL_DOWNLOAD},
#endif
  {MENU_UPDATE, XZ_T("Updates", "检查更新"), LV_SYMBOL_REFRESH},
  {MENU_RETURN, XZ_T("Back", "返回"), LV_SYMBOL_LEFT},
};
enum { MENU_COUNT = sizeof settings_items / sizeof settings_items[0], UPDATE_ROW = MENU_COUNT - 2 };
static struct {
  lv_obj_t *root, *previous, *portrait, *message, *badge, *title, *radio_meter, *update_dots;
  lv_obj_t *choice[MENU_COUNT], *caption[MENU_COUNT], *icon[MENU_COUNT], *volume_value, *volume_bar;
  lv_timer_t *motion;
  ui_battery_icon_t battery;
  xz_view_t view;
  const companion_portrait_t *art;
  unsigned page, selection, frame, blink_cycle;
  unsigned edit_volume, menu_first, dot_count;
  xz_installer_status_t installer_state;
  uint32_t expression_at, blink_started, blink_delay;
  bool greeting, setting_error, welcome_drawn, official_dark, radio_started, installer_from_welcome, waiting_for_update;
  const xz_theme_t *installed;
} X;
static void welcome_drawn(lv_event_t *event) { (void)event; X.welcome_drawn = true; }
bool ui_xiaozhi_welcome_drawn(void) { return X.welcome_drawn; }
static void screen_loaded(lv_event_t *event) {
  lv_obj_t *screen = lv_event_get_target_obj(event);
  // The board has already set the rounded background. Every item on this
  // screen fits inside its 30px corners, so compositing the entire subtree
  // into an intermediate ARGB layer is unnecessary on this small heap.
  if (lv_obj_get_style_radius(screen, LV_PART_MAIN) <= 30)
    lv_obj_set_style_clip_corner(screen, false, LV_PART_MAIN);
}
static int battery_percent = -1, battery_level;
void ui_xiaozhi_set_battery(int percent, int level) {
  battery_percent = percent; battery_level = level;
  if (X.root) ui_theme_battery_set(&X.battery, percent, level);
}
enum { CHAT, APPEARANCE, MENU, HELP, INTERRUPT_MODE, VOLUME, BRIGHTNESS, SLEEP_TIME, INSTALL_GUIDE, UPDATE_PAGE };
static unsigned saved_brightness = 100, saved_sleep_minutes = 5;
void ui_xiaozhi_set_device_settings(unsigned brightness, unsigned sleep_minutes) {
  saved_brightness = brightness >= 10 && brightness <= 100 ? brightness : 100;
  saved_sleep_minutes = sleep_minutes <= 1440 ? sleep_minutes : 5;
}
static void render(void);
static bool has_binding_code(const xz_view_t *view) {
  return view->phase == XZ_BIND && view->code[0];
}
static bool value_page(void) { return X.page == VOLUME || X.page == BRIGHTNESS || X.page == SLEEP_TIME; }
static const setting_item_t *item_at(unsigned row) {
  if (X.view.update_available && row > 0 && row <= UPDATE_ROW)
    row = row == 1 ? UPDATE_ROW : row - 1;
  return &settings_items[row];
}
static unsigned menu_row(unsigned action) {
  for (unsigned row = 0; row < MENU_COUNT; ++row)
    if (item_at(row)->action == action) return row;
  return 0;
}
static unsigned settings_menu(void) {
  return menu_row(X.page == VOLUME ? MENU_VOLUME : X.page == BRIGHTNESS ? MENU_BRIGHTNESS :
                  X.page == SLEEP_TIME ? MENU_SLEEP : MENU_INTERRUPT);
}
static const char *phase_name(xz_phase_t p) {
  switch (p) {
  case XZ_BOOT: case XZ_WELCOME: case XZ_SETUP: case XZ_LISTEN:
    return "";
  case XZ_WIFI:
    return XZ_T("Connecting Wi-Fi", "正在连接 Wi-Fi");
  case XZ_RECONNECT_WIFI:
    return XZ_T("Reconnecting Wi-Fi", "正在重连 Wi-Fi");
  case XZ_CLOUD:
    return XZ_T("Connected", "联网成功");
  case XZ_BIND:
    return XZ_T("Pair Your Device", "绑定设备，配置角色");
  case XZ_FAREWELL:
    return XZ_T("Goodbye", "拜拜");
  case XZ_WAKING:
    return XZ_T("Connecting...", "正在连接");
  case XZ_STANDBY:
    return X.view.reconnecting_wifi ? XZ_T("Waiting for Wi-Fi", "等待网络") : XZ_T("Ready", "在线待机");
  case XZ_READY:
    return XZ_T("Here with You", "在你身边");
  case XZ_THINK:
    return XZ_T("Thinking...", "想一想");
  case XZ_RADIO: return XZ_T("Radio Playing", "正在听广播");
  case XZ_SPEAK:
    return XZ_T("Speaking...", "和你说话");
  case XZ_ERROR:
    if (X.view.restart_required || X.view.stage == XZ_STAGE_DEVICE) return XZ_T("Device Unavailable", "设备暂不可用");
    switch (X.view.stage) {
    case XZ_STAGE_WIFI: return XZ_T("Wi-Fi Disconnected", "Wi-Fi 未连接");
    case XZ_STAGE_CLOUD: return XZ_T("Service Offline", "小智服务未连接");
    case XZ_STAGE_BIND: return XZ_T("Pairing Incomplete", "设备绑定未完成");
    case XZ_STAGE_VOICE: return XZ_T("Voice Disconnected", "语音连接未完成");
    default: return XZ_T("Connection Failed", "连接未完成");
    }
  case XZ_OFF:
    return XZ_T("Chat Ended", "对话已结束");
  default:
    return XZ_T("Connecting...", "正在连接");
  }
}
static unsigned chat_control_count(xz_phase_t phase) {
  if (phase == XZ_WELCOME || phase == XZ_BOOT) return 1;
  return phase == XZ_FAREWELL || phase == XZ_WAKING || phase == XZ_STANDBY || phase == XZ_READY || phase == XZ_LISTEN ||
         phase == XZ_THINK || phase == XZ_SPEAK || phase == XZ_RADIO ? 3 : 2;
}
static lv_obj_t *text(const char *s, int x, int y, int w, const lv_font_t *font,
                      uint32_t color) {
  return ui_theme_text(X.root, s, x, y, w, font, color);
}
// The firmware stores well-formed UTF-8. Fall back to 小智 rather than draw
// blank boxes for a nickname the title font cannot render.
static const char *chat_title(void) {
  const unsigned char *p = (const unsigned char *)X.view.title;
  lv_font_glyph_dsc_t glyph;
  if (!*p) return XZ_T("XiaoZhi", "小智");
  while (*p) {
    unsigned extra = *p < 0x80 ? 0 : *p < 0xE0 ? 1 : *p < 0xF0 ? 2 : 3;
    uint32_t cp = extra ? *p & (0x3F >> extra) : *p;
    for (unsigned k = 1; k <= extra; k++) cp = cp << 6 | (p[k] & 0x3F);
    if (!lv_font_get_glyph_dsc(&ui_font_title, &glyph, cp, 0)) return XZ_T("XiaoZhi", "小智");
    p += extra + 1;
  }
  return X.view.title;
}
static void center(lv_obj_t *o) {
  lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
}
static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, bool focused) {
  lv_obj_t *o = ui_theme_panel(parent, x, y, w, h, false);
  lv_obj_set_style_radius(o, 12, 0);
  lv_obj_set_style_border_width(o, 1, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(focused ? XZ_UI_ACCENT : XZ_UI_PANEL), 0);
  lv_obj_set_style_border_color(o, lv_color_hex(focused ? XZ_UI_ACCENT : XZ_UI_LINE), 0);
  return o;
}
static void footer(const char *hint) {
  center(text(hint, 16, 292, 208, &ui_font_caption, XZ_UI_MUTED));
}
static void message_text(const char *detail) {
  const xz_theme_t *pack = X.view.avatar == XZ_OFFICIAL_AVATAR ? xz_theme_installed() : NULL;
  if (pack && pack->hide_subtitle && (X.view.phase == XZ_SPEAK || X.view.phase == XZ_THINK)) {
    lv_label_set_text(X.message, "");
    return;
  }
  lv_point_t size;
  const lv_font_t *font=X.view.avatar==XZ_OFFICIAL_AVATAR?ui_official_font():&ui_font_body;
  lv_text_get_size(&size, detail, font, 0, 3, 196, LV_TEXT_FLAG_NONE);
  int y = 6;
  if (size.y <= font->line_height && font->line_height <= 48)
    y = (54 - font->line_height) / 2;
  else if (X.view.avatar == XZ_OFFICIAL_AVATAR)
    y = LV_CLAMP(1, (54 - 2 * font->line_height - 3) / 2, 6);
  lv_label_set_text(X.message, detail);
  lv_obj_set_pos(X.message, 10, y);
  lv_obj_set_height(X.message, 54 - 2 * y);
}
static const char *primary_action(xz_phase_t phase) {
  if (phase == XZ_STANDBY) return XZ_T("Chat", "对话");
  if (phase == XZ_SPEAK || phase == XZ_THINK) return XZ_T("Stop", "打断");
  return XZ_T("End", "结束");
}
static void set_focus(unsigned index, bool selected) {
  if (index >= MENU_COUNT || !X.choice[index]) return;
  lv_obj_set_style_bg_color(X.choice[index], lv_color_hex(selected ? XZ_UI_ACCENT : XZ_UI_PANEL), 0);
  lv_obj_set_style_border_color(X.choice[index], lv_color_hex(selected ? XZ_UI_ACCENT : XZ_UI_LINE), 0);
  lv_obj_set_style_text_color(X.caption[index], lv_color_hex(selected ? XZ_UI_ON_ACCENT : XZ_UI_INK), 0);
  if (X.icon[index])
    lv_obj_set_style_text_color(X.icon[index], lv_color_hex(selected ? XZ_UI_ON_ACCENT : XZ_UI_ACCENT), 0);
}
static void select_item(unsigned next) {
  if (X.selection == next) return;
  if (X.page == MENU && (next < X.menu_first || next >= X.menu_first + 5)) {
    X.selection = next; render(); return;
  }
  set_focus(X.selection, false);
  X.selection = next;
  set_focus(next, true);
}
static void menu_update_dot(lv_event_t *event) {
  if (!X.view.update_available) return;
  lv_area_t box;
  lv_obj_get_coords(lv_event_get_target_obj(event), &box);
  lv_area_t dot = PASSPORT_XIAOZHI_EN
      ? (lv_area_t){box.x2 - 10, box.y1 + 3, box.x2 - 3, box.y1 + 10}
      : (lv_area_t){box.x2 - 12, box.y1 + 4, box.x2 - 4, box.y1 + 12};
  lv_draw_rect_dsc_t rect;
  lv_draw_rect_dsc_init(&rect);
  rect.radius = LV_RADIUS_CIRCLE;
  rect.bg_color = lv_color_hex(0xFF936D);
  rect.border_color = lv_color_hex(0x59352E);
  rect.bg_opa = rect.border_opa = LV_OPA_COVER;
  rect.border_width = 1;
  lv_draw_rect(lv_event_get_layer(event), &rect, &dot);
}
static void control(const char *s, unsigned i, unsigned count, int y) {
  int width = (216 - (count - 1) * 6) / (int)count;
  lv_obj_t *box = panel(X.root, 12 + i * (width + 6), y, width, 32,
                                 X.selection == i);
  bool compact = PASSPORT_XIAOZHI_EN && count == 3;
  lv_obj_t *l = ui_theme_text(box, s, 2, compact ? 7 : 5, width - 4,
                              compact ? &ui_font_body : &ui_font_title,
                              X.selection == i ? XZ_UI_ON_ACCENT : XZ_UI_INK);
  center(l);
  X.choice[i] = box; X.caption[i] = l;
  if (X.page == CHAT && count > 1 && i == count - 1)
    lv_obj_add_event_cb(box, menu_update_dot, LV_EVENT_DRAW_POST, NULL);
  if (count == 1 && !strcmp(s, XZ_T("Set Up Wi-Fi", "配置网络")))
    X.icon[i] = ui_theme_text(box, LV_SYMBOL_WIFI, PASSPORT_XIAOZHI_EN ? 20 : 35, 9, 22, &lv_font_montserrat_14,
                             X.selection == i ? XZ_UI_ON_ACCENT : XZ_UI_ACCENT);
}
static void radio_draw(lv_event_t *event) {
  lv_area_t area; lv_obj_get_coords(lv_event_get_target_obj(event), &area);
  lv_layer_t *layer = lv_event_get_layer(event);
  lv_draw_rect_dsc_t bar; lv_draw_rect_dsc_init(&bar);
  bar.bg_opa = LV_OPA_COVER; bar.radius = 4;
  // A small playback indicator, not a sampled spectrum. Only this 136x64
  // region is invalidated; there are no decoded animation frames or layers.
  static const uint8_t heights[] = {10,18,32,48,38,24,14,8};
  unsigned tick = lv_tick_elaps(X.expression_at) / 160;
  for (unsigned i = 0; i < 7; i++) {
    unsigned h = X.view.output_active ? heights[(tick + i * 3) % 8] : 6;
    bar.bg_color = lv_color_hex(X.view.output_active ? XZ_UI_ACCENT : XZ_UI_LINE);
    int x = area.x1 + 16 + (int)i * 16, y = area.y1 + (64 - (int)h) / 2;
    lv_area_t a = {x,y,x+7,y+(int)h-1}; lv_draw_rect(layer,&bar,&a);
  }
}
static void motion(lv_timer_t *timer) {
  if (X.update_dots) {
    X.dot_count = X.dot_count % 3 + 1;
    lv_label_set_text_static(X.update_dots, "..." + (3 - X.dot_count));
    return;
  }
  if (X.root && X.radio_meter) {
    if (X.view.output_active) lv_obj_invalidate(X.radio_meter);
    if (timer) {
      lv_timer_set_period(timer,160);
      if (X.view.output_active) lv_timer_resume(timer); else lv_timer_pause(timer);
    }
    return;
  }
  if (X.root && X.portrait && X.view.avatar==XZ_OFFICIAL_AVATAR) {
    unsigned delay=ui_official_expression(X.portrait,&X.view,lv_tick_elaps(X.expression_at));
    if(timer){if(delay){lv_timer_set_period(timer,delay);lv_timer_resume(timer);}else lv_timer_pause(timer);}
    return;
  }
  if (!X.root || !X.portrait || !X.art || !X.art->frames) {
    if (timer) lv_timer_pause(timer);
    return;
  }
  uint32_t age = lv_tick_elaps(X.expression_at);
  uint32_t blink = lv_tick_elaps(X.blink_started);
  if (blink >= X.blink_delay + 140) {
    X.blink_started = lv_tick_get(); blink = 0;
    X.blink_delay = 3400 + (++X.blink_cycle * 791 + X.view.avatar * 421) % 2000;
  }
  unsigned frame = COMPANION_IDLE;
  bool speaking = X.page == CHAT && X.view.output_active &&
      (X.view.phase == XZ_SPEAK || X.view.phase == XZ_FAREWELL || X.view.phase == XZ_WELCOME);
  uint32_t next = blink < X.blink_delay ? X.blink_delay - blink : X.blink_delay + 140 - blink;
  if (X.page == CHAT) {
    if (X.view.phase == XZ_LISTEN) frame = COMPANION_LISTEN;
    else if (X.view.phase == XZ_THINK) frame = COMPANION_THINK;
    else if (speaking) {
      frame = (age / 180) % 2 ? COMPANION_IDLE : COMPANION_TALK;
      if (180 - age % 180 < next) next = 180 - age % 180;
    } else if (X.view.phase == XZ_READY && X.greeting && age < 650) {
      frame = COMPANION_HAPPY;
      if (650 - age < next) next = 650 - age;
    }
  }
  if (blink >= X.blink_delay) frame = speaking ? COMPANION_HAPPY : COMPANION_BLINK;
  if (frame != X.frame) {
    lv_image_set_src(X.portrait, &X.art->frames[frame]);
    X.frame = frame;
  }
  // Idle wakes only for the next blink, not at animation-frame frequency.
  if (timer) lv_timer_set_period(timer, next ? next : 1);
}
static void speaking_mouth(lv_event_t *event) {
  // Native geometry on the existing portrait: no extra bitmap, object or timer.
  // The male's old 13x9 mouth was difficult to read at 144px.
  if (X.view.avatar!=1 || !X.view.output_active || X.page!=CHAT ||
      (X.frame!=COMPANION_TALK && X.frame!=COMPANION_HAPPY) ||
      (X.view.phase!=XZ_SPEAK && X.view.phase!=XZ_FAREWELL && X.view.phase!=XZ_WELCOME)) return;
  lv_area_t face; lv_obj_get_coords(lv_event_get_target_obj(event),&face);
  lv_layer_t *layer=lv_event_get_layer(event);
  lv_draw_rect_dsc_t mouth; lv_draw_rect_dsc_init(&mouth);
  mouth.bg_opa=LV_OPA_COVER; mouth.bg_color=lv_color_hex(0x56251F);
  mouth.radius=LV_RADIUS_CIRCLE; mouth.border_width=1;
  mouth.border_color=lv_color_hex(0x8C4232); mouth.border_opa=LV_OPA_COVER;
  lv_area_t open={face.x1+64,face.y1+107,face.x1+84,face.y1+123};
  lv_draw_rect(layer,&mouth,&open);
  mouth.bg_color=lv_color_hex(0xDE785E); mouth.border_width=0; mouth.radius=4;
  lv_area_t tongue={face.x1+68,face.y1+117,face.x1+80,face.y1+122};
  lv_draw_rect(layer,&mouth,&tongue);
}
static void show_portrait(int y) {
  if (X.view.avatar==XZ_OFFICIAL_AVATAR) {
    X.portrait=ui_official_stage(X.root,y);motion(X.motion);return;
  }
  if (!X.art || !X.art->frames) {
    center(text(XZ_T("Avatar not ready", "形象资源未就绪"), 20, y + 64, 200, &ui_font_title, XZ_UI_INK));
    return;
  }
  X.portrait = lv_image_create(X.root);
  lv_obj_add_event_cb(X.portrait,speaking_mouth,LV_EVENT_DRAW_POST,NULL);
  lv_obj_set_pos(X.portrait, 48, y);
  X.frame = COMPANION_FACE_COUNT;
  motion(X.motion);
  lv_timer_resume(X.motion);
}
static void render(void) {
  if (X.motion) lv_timer_pause(X.motion);
  X.welcome_drawn = false;
  lv_obj_clean(X.root);
  X.portrait = X.message = X.badge = X.title = X.volume_value = X.volume_bar = X.radio_meter = X.update_dots = NULL;
  memset(X.choice, 0, sizeof X.choice); memset(X.caption, 0, sizeof X.caption);
  memset(X.icon, 0, sizeof X.icon);
  if (X.page == CHAT && X.view.phase == XZ_SETUP) {
    text(XZ_T("Wi-Fi Setup", "配置网络"), 16, 14, 180, &ui_font_title, XZ_UI_INK);
  } else if (X.page == CHAT && X.view.phase == XZ_RADIO) {
    text(XZ_T("Internet Radio", "网络电台"), 16, 14, 180, &ui_font_title, XZ_UI_INK);
  } else if (X.page == CHAT) {
    text("FoloToy", 16, 16, 72, &lv_font_montserrat_14, XZ_UI_ACCENT);
    X.title = text(chat_title(), 93, 12, 100, &ui_font_title, XZ_UI_INK);
    lv_obj_set_height(X.title, 24); // One line: long nicknames end in dots.
    lv_label_set_long_mode(X.title, LV_LABEL_LONG_DOT);
  } else if (X.page == MENU) {
    char title[48] = XZ_T("Settings", "小智设置");
    if (X.view.firmware_version)
      snprintf(title, sizeof title, XZ_T("Settings %s", "小智设置  %s"), X.view.firmware_version);
    text(title, 16, 14, 180, PASSPORT_XIAOZHI_EN && X.view.firmware_version ? &ui_font_body : &ui_font_title, XZ_UI_INK);
  } else text(X.page == APPEARANCE ? XZ_T("Appearance", "换个形象") :
       X.page == INTERRUPT_MODE ? XZ_T("Interrupt Mode", "打断方式") : X.page == VOLUME ? XZ_T("Volume", "调整音量") :
       X.page == BRIGHTNESS ? XZ_T("Brightness", "屏幕亮度") : X.page == SLEEP_TIME ? XZ_T("Auto Sleep", "休眠时间") : X.page == UPDATE_PAGE ? XZ_T("Check Updates", "检查更新") :
       XZ_INSTALLER_ENTRY_ENABLED && X.page == INSTALL_GUIDE ? XZ_T("Switch Play", "手机安装玩法") : XZ_T("Agent Setup", "智能体设置"), 16, 14, 180, &ui_font_title, XZ_UI_INK);
  ui_theme_battery_create(&X.battery, X.root);
  ui_theme_battery_set(&X.battery, battery_percent, battery_level);
  if (X.page == UPDATE_PAGE) {
    bool result = X.view.phase == XZ_UPDATE_RESULT || X.view.phase == XZ_ERROR;
    bool installing = X.view.phase == XZ_INSTALLING_UPDATE;
    const char *msg = (result || installing || X.view.phase == XZ_UPDATING || X.view.phase == XZ_WIFI) ? X.view.detail : XZ_T("Checking for updates", "正在检查更新");
    center(text(msg, 12, 108, 216, &ui_font_title, XZ_UI_INK));
    if (!result) {
      X.dot_count = 1;
      X.update_dots = text(".", 104, 165, 48, &lv_font_montserrat_28, XZ_UI_ACCENT);
      lv_obj_set_style_text_letter_space(X.update_dots, 4, 0);
      lv_timer_set_period(X.motion, 360);
      lv_timer_reset(X.motion);
      lv_timer_resume(X.motion);
      if (!installing) center(text(XZ_T("Auto-installs if newer", "发现新版会自动安装"), 12, 207, 216, &ui_font_body, XZ_UI_MUTED));
    }
    if (result) {
      control(XZ_T("Retry", "重试"), 0, 2, 251);
      control(XZ_T("Back", "返回"), 1, 2, 251);
      footer(XZ_T("Up/Down · OK", "上下选择 · 确定执行"));
    } else if (!installing) {
      control(XZ_T("Back", "返回"), 0, 1, 251);
      footer(XZ_T("OK · Back", "确定返回"));
    }
    return;
  }
  if (XZ_INSTALLER_ENTRY_ENABLED && X.page == INSTALL_GUIDE) {
    if (X.installer_state == XZ_INSTALLER_READY) {
      lv_obj_t *code = lv_image_create(X.root);
      lv_image_set_src(code, &install_wechat_code);
      lv_obj_set_pos(code, (240 - WECHAT_CODE_SIZE) / 2, 47);
      center(text(XZ_T("Scan with App / WeChat", "微信扫码打开小程序"), 12, 202, 216, &ui_font_body, XZ_UI_INK));
      center(text(XZ_T("App -> Install -> Scan QR", "App 安装软件 → 扫一扫安装"), 8, 226, 224, &ui_font_caption, XZ_UI_ACCENT));
      center(text(XZ_T("Follow App to scan device", "按 App 提示扫这张卡的设备码"), 12, 245, 216, &ui_font_caption, XZ_UI_MUTED));
      lv_obj_t *enter = panel(X.root, 12, 266, 216, 27, true);
      center(ui_theme_text(enter, XZ_T("Hold Up for Installer", "按住上键至安装界面出现"), 2, 2, 210, &ui_font_body, XZ_UI_ON_ACCENT));
    } else if (X.installer_state == XZ_INSTALLER_LEGACY) {
      text(XZ_T("Legacy Partition", "这张卡使用旧分区"), 16, 91, 208, &ui_font_title, XZ_UI_INK);
      text(XZ_T("Flash the full USB package\nwith wireless installer.", "用电脑通过 USB 写入\n小智「含安装器」首刷包。"), 16, 130, 208, &ui_font_body, XZ_UI_INK);
      text(XZ_T("First USB flash resets saved settings.", "首刷会清除卡上的原有配置。"), 16, 210, 208, &ui_font_caption, XZ_UI_MUTED);
    } else if (X.installer_state == XZ_INSTALLER_EMPTY || X.installer_state == XZ_INSTALLER_INVALID) {
      text(X.installer_state == XZ_INSTALLER_EMPTY ? XZ_T("Installer Missing", "安装器分区是空的") : XZ_T("Installer Invalid", "安装器镜像无效"),
           16, 91, 208, &ui_font_title, XZ_UI_INK);
      text(XZ_T("Run USB recovery from a\ncomputer to restore the\nwireless installer.", "已是手机安装分区。用电脑\n运行七段包内的 USB 检查，\n按结果补写安装器。"), 16, 130, 208, &ui_font_body, XZ_UI_INK);
    } else if (X.installer_state == XZ_INSTALLER_RETRY) {
      text(XZ_T("Check Incomplete", "安装器检查未完成"), 16, 91, 208, &ui_font_title, XZ_UI_INK);
      text(XZ_T("Press OK to retry, or hold\nUp while powering on to\nenter the installer.", "按确定重试。也可在关机后\n按住上键开机，看到安装\n界面再松手。"), 16, 130, 208, &ui_font_body, XZ_UI_INK);
    } else {
      text(XZ_T("Checking installer…", "正在检查卡上的安装器…"), 16, 112, 208, &ui_font_body, XZ_UI_INK);
    }
    footer(XZ_T("Down · Back", "下键 · 返回"));
    return;
  }
  if (X.page == CHAT && X.view.phase == XZ_RADIO) {
    X.radio_started = X.view.output_active;
    X.badge = text(X.radio_started ? XZ_T("Now Playing", "正在播放") : XZ_T("Tuning Radio...", "正在连接电台"), 14,54,212,&ui_font_body,XZ_UI_ACCENT);
    center(X.badge);
    X.message = text(X.view.detail,16,91,208,&ui_font_title,XZ_UI_INK);
    center(X.message);lv_obj_set_height(X.message,48);
    lv_label_set_long_mode(X.message,LV_LABEL_LONG_DOT);
    X.radio_meter=lv_obj_create(X.root);lv_obj_remove_style_all(X.radio_meter);
    lv_obj_set_pos(X.radio_meter,52,150);lv_obj_set_size(X.radio_meter,136,64);
    lv_obj_remove_flag(X.radio_meter,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(X.radio_meter,radio_draw,LV_EVENT_DRAW_MAIN,NULL);
    center(text(XZ_T("Listen Live", "听见此刻"),16,225,208,&ui_font_body,XZ_UI_MUTED));
    center(text(XZ_T("Up · Next Station", "上键 · 换台"),16,250,208,&ui_font_body,XZ_UI_MUTED));
    lv_obj_t *back=panel(X.root,54,276,132,30,false);
    center(ui_theme_text(back,XZ_T("Down · Back", "下键 · 返回"),2,4,128,&ui_font_title,XZ_UI_INK));
    motion(X.motion);
    return;
  }
  if (X.page == MENU) {
    if (X.selection < X.menu_first) X.menu_first = X.selection;
    if (X.selection >= X.menu_first + 5) X.menu_first = X.selection - 4;
    if (X.menu_first > MENU_COUNT - 5) X.menu_first = MENU_COUNT - 5;
    for (unsigned i = X.menu_first; i < X.menu_first + 5; i++) {
      const setting_item_t *item = item_at(i);
      bool marked = X.view.update_available && item->action == MENU_UPDATE;
      lv_obj_t *row =
          panel(X.root, 14, 54 + 45 * (i - X.menu_first), 212, 38, X.selection == i);
      X.choice[i] = row;
      X.icon[i] = ui_theme_text(row, item->icon, 12, 11, 22, &lv_font_montserrat_14,
                    X.selection == i ? XZ_UI_ON_ACCENT : XZ_UI_ACCENT);
      X.caption[i] = ui_theme_text(row, item->label, 42, 8, marked ? 99 : 158,
                    item->action == MENU_INSTALL ? &ui_font_body : &ui_font_title,
                    X.selection == i ? XZ_UI_ON_ACCENT : XZ_UI_INK);
      if (marked) {
        lv_obj_t *tag = lv_label_create(row);
        lv_label_set_text_static(tag, XZ_T("NEW", "新版本"));
        lv_obj_set_pos(tag, 146, 7);
        lv_obj_set_size(tag, 57, 23);
        lv_obj_set_style_radius(tag, 8, 0);
        lv_obj_set_style_border_width(tag, 1, 0);
        lv_obj_set_style_border_color(tag, lv_color_hex(0x7C523D), 0);
        lv_obj_set_style_bg_color(tag, lv_color_hex(0x392C27), 0);
        lv_obj_set_style_bg_opa(tag, LV_OPA_COVER, 0);
        lv_obj_set_style_text_font(tag, &ui_font_body, 0);
        lv_obj_set_style_text_color(tag, lv_color_hex(0xFFBB91), 0);
        lv_obj_set_style_pad_top(tag, (23 - lv_font_get_line_height(&ui_font_body)) / 2 - 1, 0);
        center(tag);
      }
    }
    char hint[64]; snprintf(hint, sizeof hint, XZ_T("%u-%u/%u   Up/Down", "%u-%u/%u   上下选择"), X.menu_first + 1, X.menu_first + 5, MENU_COUNT);
    footer(hint);
    return;
  }
  if (X.page == INTERRUPT_MODE) {
    const char *modes[] = {XZ_T("Button Interrupt", "按键打断"), XZ_T("Voice Interrupt (Beta)", "自然打断（测试功能）"), XZ_T("Back to Menu", "返回菜单")};
    for (unsigned i = 0; i < 3; ++i) {
      lv_obj_t *row = panel(X.root, 14, 76 + 53 * i, 212, 43, X.selection == i);
      X.choice[i] = row;
      X.caption[i] = ui_theme_text(row, modes[i], 12, 10, 188,
                    (i == 1 || PASSPORT_XIAOZHI_EN) ? &ui_font_body : &ui_font_title, X.selection == i ? XZ_UI_ON_ACCENT : XZ_UI_INK);
    }
    if (X.setting_error) text(XZ_T("Save failed, retry", "保存失败，请重试"), 16, 244, 208, &ui_font_title, XZ_UI_ACCENT);
    else
      text(XZ_T("Best in a quiet room", "自然打断建议环境安静"), 16, 244, 208, &ui_font_caption, XZ_UI_MUTED);
    footer(XZ_T("Up/Down · OK to Pick", "上下选择   确定选用"));
    return;
  }
  if (value_page()) {
    char volume[16]; snprintf(volume, sizeof volume, "%u", X.edit_volume);
    X.volume_value = text(volume, 16, 91, 208, &xz_volume_digits, XZ_UI_INK);
    center(X.volume_value);
    if (X.page == SLEEP_TIME) {
      lv_label_set_text_fmt(X.volume_value, "%u", X.edit_volume);
      center(text(X.edit_volume ? XZ_T("min auto sleep", "分钟后休眠") : XZ_T("Never sleep", "不自动休眠"), 16, 165, 208, &ui_font_title, XZ_UI_INK));
      center(text(XZ_T("Starts after chat ends", "结束对话后开始计时"), 16, 211, 208, &ui_font_body, XZ_UI_MUTED));
      center(text(X.setting_error ? XZ_T("Save failed, retry", "保存失败，请重试") : XZ_T("Up/Down · OK Save", "上下调整 · 确定保存"), 12, 249, 216, &ui_font_body,
                  X.setting_error ? XZ_UI_ACCENT : XZ_UI_MUTED));
      footer(XZ_T("Hold OK to Cancel", "长按确定   取消"));
      return;
    }
    lv_obj_t *bar = X.volume_bar = lv_bar_create(X.root);
    lv_obj_set_pos(bar, 40, 170); lv_obj_set_size(bar, 160, 12);
    lv_obj_set_style_bg_color(bar, lv_color_hex(XZ_UI_LINE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(XZ_UI_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 6, LV_PART_INDICATOR);
    text(X.page == BRIGHTNESS ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_VOLUME_MID, 16, 167, 20, &lv_font_montserrat_14, XZ_UI_ACCENT);
    text(X.page == BRIGHTNESS ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_VOLUME_MAX, 204, 167, 24, &lv_font_montserrat_14, XZ_UI_ACCENT);
    lv_bar_set_range(bar, 0, 100); lv_bar_set_value(bar, X.edit_volume, LV_ANIM_OFF);
    center(text(XZ_T("Up/Down · OK Save", "上下调整 · 确定保存"), 12, 215, 216, PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title, XZ_UI_INK));
    if (X.setting_error) center(text(XZ_T("Save failed, retry", "保存失败，请重试"), 12, 249, 216, PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title, XZ_UI_ACCENT));
    footer(XZ_T("Hold OK to Cancel", "长按确定   取消"));
    return;
  }
  if (X.page == HELP) {
    center(text("xiaozhi.me", 16, 67, 208, &lv_font_montserrat_24, XZ_UI_ACCENT));
    center(text(XZ_T("XiaoZhi Console", "登录小智控制台"), 16, 108, 208, &ui_font_title, XZ_UI_INK));
    panel(X.root, 14, 148, 212, 97, false);
    if (has_binding_code(&X.view)) {
      center(text(XZ_T("Enter code to pair", "添加设备时输入"), 22, 161, 196, &ui_font_body, XZ_UI_INK));
      center(text(X.view.code, 22, 193, 196, &lv_font_montserrat_28, XZ_UI_ACCENT));
    } else {
      center(text(XZ_T("Connect Wi-Fi first\nCode shows on chat page", "首次绑定请先联网\n六位码会显示在对话页"), 18, 158, 204, &ui_font_body, XZ_UI_INK));
      center(text(XZ_T("Ready to chat = paired", "能正常对话就已绑定"), 20, 212, 200, &ui_font_body, XZ_UI_MUTED));
    }
    control(XZ_T("Back", "返回"), 0, 1, 274);
    return;
  }
  if (X.page == CHAT && (X.view.phase == XZ_BOOT || X.view.phase == XZ_WELCOME)) {
    show_portrait(49);
    if (X.view.phase == XZ_WELCOME) {
      center(text(XZ_T("Hi, I'm FoloToy XiaoZhi", "hi，我是FoloToy的小智"), 14, 205, 212, PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title, XZ_UI_INK));
      center(text(XZ_T("Press OK to set up Wi-Fi", "短按右下键配置网络"), 14, 234, 212, &ui_font_body, XZ_UI_MUTED));
      if (XZ_INSTALLER_ENTRY_ENABLED)
        center(text(XZ_T("Hold OK to switch plays", "长按右下键可用手机装玩法"), 14, 252, 212, &ui_font_caption, XZ_UI_MUTED));
      control(XZ_T("Set Up Wi-Fi", "配置网络"), 0, 1, 274);
      lv_obj_add_event_cb(X.choice[0], welcome_drawn, LV_EVENT_DRAW_POST, NULL);
    }
    return;
  }
  if (X.page == CHAT && (X.view.phase == XZ_SETUP || X.view.phase == XZ_BIND ||
                         X.view.phase == XZ_WIFI || X.view.phase == XZ_RECONNECT_WIFI || X.view.phase == XZ_CLOUD ||
                         X.view.phase == XZ_ERROR || X.view.phase == XZ_OFF)) {
    if (X.view.phase == XZ_SETUP) {
      panel(X.root, 12, 50, 216, 88, false);
      panel(X.root, 12, 148, 216, 88, false);
      if (*X.view.detail) {
        X.message=text(X.view.detail,16,245,208,&ui_font_title,XZ_UI_ACCENT);
        lv_obj_set_height(X.message,22);
        lv_label_set_long_mode(X.message,LV_LABEL_LONG_DOT);
      }
      text("1",24,63,22,&lv_font_montserrat_14,XZ_UI_ACCENT);
      text(XZ_T("Join Wi-Fi Hotspot", "手机连接热点"),46,60,174,PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title,XZ_UI_INK);
      lv_obj_t *ssid=text(X.view.hotspot,24,100,192,&ui_font_title,XZ_UI_ACCENT);
      lv_obj_set_height(ssid,24);lv_label_set_long_mode(ssid,LV_LABEL_LONG_SCROLL_CIRCULAR);
      text("2",24,161,22,&lv_font_montserrat_14,XZ_UI_ACCENT);
      text(XZ_T("Open in Browser", "浏览器打开"),46,158,174,PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title,XZ_UI_INK);
      text("192.168.4.1",24,193,192,&lv_font_montserrat_24,XZ_UI_ACCENT);
      if (!*X.view.detail) center(text(XZ_T("Pick or add 2.4G Wi-Fi", "选择或添加 2.4G Wi-Fi"),12,245,216,&ui_font_body,XZ_UI_MUTED));
    } else if (X.view.phase == XZ_BIND) {
      text(XZ_T("Wi-Fi Connected", "联网成功"), 16, 65, 208, &ui_font_title, XZ_UI_ACCENT);
      text(XZ_T("Visit xiaozhi.me", "请前往 xiaozhi.me"), 16, 101, 208, &ui_font_title, XZ_UI_ACCENT);
      text(XZ_T("Sign in to", "登录并进入"), 16, 136, 96, &ui_font_title, XZ_UI_INK);
      text(XZ_T("Console", "控制台"), 116, 136, 108, &ui_font_title, XZ_UI_ACCENT);
      text(XZ_T("Enter pairing code", "添加设备时输入"), 16, 170, 208, &ui_font_title, XZ_UI_INK);
      center(text(X.view.code, 16, 207, 208, &lv_font_montserrat_28, XZ_UI_ACCENT));
      center(text(XZ_T("to pair device", "绑定"), 16, 244, 208, &ui_font_title, XZ_UI_INK));
    } else {
      text(phase_name(X.view.phase), 16, 71, 208, &ui_font_title, XZ_UI_ACCENT);
      X.message = text(X.view.detail, 16, 111, 208, PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title, XZ_UI_INK);
      bool binding_code = X.view.stage == XZ_STAGE_BIND && X.view.code[0];
      lv_obj_set_height(X.message, binding_code ? 89 : 121);
      // Errors retain their complete text. Scroll overflow rather than replacing
      // the ending (often the actual cause/action) with an ellipsis.
      lv_label_set_long_mode(X.message, X.view.phase == XZ_ERROR
          ? (PASSPORT_XIAOZHI_EN ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_SCROLL)
          : LV_LABEL_LONG_DOT);
      if (X.view.phase == XZ_ERROR && binding_code)
        center(text(X.view.code, 16, 208, 208, &lv_font_montserrat_28, XZ_UI_ACCENT));
      if (X.view.wifi_saved)
        text(XZ_T("Wi-Fi Saved", "Wi-Fi 已保存"), 16, 244, 208, &ui_font_title, XZ_UI_ACCENT);
    }
    const char *action = XZ_T("Wait", "请稍候");
    if (X.view.phase == XZ_SETUP)
      action = XZ_T("Back", "返回");
    else if (X.view.phase == XZ_RECONNECT_WIFI)
      action = XZ_T("Wi-Fi", "重新配网");
    else if (X.view.restart_required)
      action = XZ_T("Restart", "重启");
    else if (X.view.phase == XZ_BIND ||
             (X.view.phase == XZ_ERROR && X.view.stage == XZ_STAGE_BIND && X.view.code[0]))
      action = XZ_T("Refresh", "重新获取");
    else if (X.view.phase == XZ_ERROR || X.view.phase == XZ_OFF)
      action = XZ_T("Retry", "重试");
    control(action, 0, 2, 274);
    control(XZ_T("Menu", "菜单"), 1, 2, 274);
    return;
  }
  char count[24];
  if(X.view.avatar==XZ_OFFICIAL_AVATAR) snprintf(count,sizeof count,XZ_T("Official Theme", "官方主题"));
  else snprintf(count, sizeof count, "%02u / 03", X.view.avatar + 1);
  X.badge = text(X.page == APPEARANCE ? count : phase_name(X.view.phase), 14, 40, 212,
       &ui_font_title, XZ_UI_ACCENT);
  show_portrait(66);
  if (X.page == APPEARANCE) {
    center(text(XZ_T("Up/Down · OK to Pick", "上下切换 · 确定选用"), 12, 236, 216, PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title, XZ_UI_INK));
    center(
        text(X.view.avatar==XZ_OFFICIAL_AVATAR ? (xz_theme_installed()?XZ_T("Official Theme Loaded", "已载入官方主题包"):XZ_T("Install via Theme Tool", "可从小智主题工具安装")) : XZ_T("Set name in Console", "名字与性格在云端设置"), 12, 274, 216, PASSPORT_XIAOZHI_EN ? &ui_font_body : &ui_font_title, XZ_UI_INK));
    return;
  }
  lv_obj_t *bubble = panel(X.root, 12, 216, 216, 54, false);
  bool official=X.view.avatar==XZ_OFFICIAL_AVATAR;
  if (official) lv_obj_set_style_bg_color(bubble,lv_color_hex(ui_official_background()),0);
  X.message = ui_theme_text(bubble,X.view.detail,10,6,196,official?ui_official_font():&ui_font_body,
                            official?ui_official_ink():XZ_UI_INK);
  lv_obj_set_height(X.message, 42);
  lv_label_set_long_mode(X.message, LV_LABEL_LONG_DOT);
  center(X.message);
  message_text(X.view.detail);
  control(primary_action(X.view.phase), 0, 3, 276);
  control(XZ_T("Style", "形象"), 1, 3, 276);
  control(XZ_T("Menu", "菜单"), 2, 3, 276);
}
void ui_xiaozhi_open(const xz_view_t *v, const companion_portrait_t *art) {
  if (X.root)
    return;
  memset(&X, 0, sizeof X);
  X.previous = lv_screen_active();
  X.root = ui_theme_screen();
  lv_obj_set_style_bg_color(X.root, lv_color_hex(XZ_UI_BG), 0);
  lv_obj_set_style_text_color(X.root, lv_color_hex(XZ_UI_INK), 0);
  lv_obj_add_event_cb(X.root, screen_loaded, LV_EVENT_SCREEN_LOADED, NULL);
  X.view = *v;
  X.art = art;
  X.expression_at = X.blink_started = lv_tick_get();
  X.blink_delay = 3400 + v->avatar * 421;
  X.motion = lv_timer_create(motion, 140, NULL);
  render();
  lv_screen_load(X.root);
}
void ui_xiaozhi_update(const xz_view_t *v, const companion_portrait_t *art) {
  if (!X.root)
    return;
  if (X.page == UPDATE_PAGE && X.waiting_for_update) {
    // The previous result can still be published while voice or the old check unwinds.
    bool new_result = (v->phase == XZ_UPDATE_RESULT || v->phase == XZ_ERROR) &&
                      v->revision != X.view.revision;
    if (!new_result && v->phase != XZ_UPDATING && v->phase != XZ_WIFI &&
        v->phase != XZ_INSTALLING_UPDATE) return;
    X.waiting_for_update = false;
  }
  bool show_fault = v->restart_required && v->phase == XZ_ERROR && X.page != CHAT;
  if (show_fault) { X.page = CHAT; X.selection = 0; }
  bool phase_changed = v->phase != X.view.phase;
  bool notice_changed = v->update_available != X.view.update_available;
  unsigned selected_action = X.page == MENU ? item_at(X.selection)->action : MENU_WIFI;
  bool audio_changed = v->output_active != X.view.output_active;
  bool link_changed = v->reconnecting_wifi != X.view.reconnecting_wifi;
  bool official=v->avatar==XZ_OFFICIAL_AVATAR;
  bool rebuild_official=(official!=(X.view.avatar==XZ_OFFICIAL_AVATAR)) ||
      (official && (X.official_dark!=xz_theme_dark() || X.installed!=xz_theme_installed()));
  X.official_dark=xz_theme_dark();X.installed=xz_theme_installed();
  bool emotion_changed=official && v->emotion!=X.view.emotion;
  bool art_changed = art != X.art || v->avatar != X.view.avatar;
  bool radio_changed = (v->phase==XZ_RADIO)!=(X.view.phase==XZ_RADIO);
  bool controls_changed = chat_control_count(v->phase) != chat_control_count(X.view.phase);
  bool detail_changed = strcmp(X.view.detail, v->detail) != 0;
  bool title_changed = strcmp(X.view.title, v->title) != 0;
  bool help_changed = X.page == HELP &&
      (has_binding_code(v) != has_binding_code(&X.view) ||
       (has_binding_code(v) && strcmp(v->code, X.view.code)));
  bool changed = show_fault || phase_changed || v->revision != X.view.revision || art_changed;
  if (phase_changed || art_changed) {
    X.greeting = X.view.phase == XZ_SPEAK && v->phase == XZ_READY;
    X.expression_at = X.blink_started = lv_tick_get();
    X.blink_delay = 3400 + v->avatar * 421;
  }
  X.view = *v;
  X.art = art;
  if (title_changed && X.title) lv_label_set_text(X.title, chat_title());
  if (notice_changed && X.page == MENU) {
    X.selection = menu_row(selected_action);
    render();
    return;
  }
  if (notice_changed && X.page == CHAT) {
    lv_obj_t *button = X.choice[chat_control_count(v->phase) - 1];
    if (button) lv_obj_invalidate(button);
  }
  if (X.page == UPDATE_PAGE) { if (phase_changed || detail_changed) render(); return; }
  if (help_changed) { render(); return; }
  if (X.page==CHAT && radio_changed) { X.selection=0; render(); return; }
  if (X.page==CHAT && v->phase==XZ_RADIO && X.radio_meter) {
    if (detail_changed) {
      lv_label_set_text(X.message,v->detail);
      X.expression_at=lv_tick_get();
      X.radio_started=v->output_active;
    }
    if (audio_changed || detail_changed) {
      X.radio_started=X.radio_started || v->output_active;
      lv_label_set_text(X.badge,X.radio_started ? XZ_T("Now Playing", "正在播放") : XZ_T("Tuning Radio...", "正在连接电台"));
      lv_obj_invalidate(X.radio_meter);motion(X.motion);lv_timer_reset(X.motion);
    }
    return;
  }
  if (rebuild_official && (X.page==CHAT || X.page==APPEARANCE)) { render();return; }
  if (emotion_changed && X.portrait) { X.expression_at=lv_tick_get();motion(X.motion); }
  if (audio_changed && X.portrait && X.page == CHAT && !phase_changed && !art_changed) {
    if (v->output_active) X.expression_at = lv_tick_get();
    motion(X.motion); lv_timer_reset(X.motion);
  }
  if (!changed || (X.page != CHAT && X.page != APPEARANCE)) return;
  if (X.page == CHAT && controls_changed) X.selection = 0;
  // Keep the portrait, speech bubble and controls alive across speech updates.
  // Changing a sentence or moving focus must not invalidate a full LCD frame.
  if (!show_fault && X.badge && ((X.portrait != NULL) == (official || (art && art->frames))) &&
      (X.page == APPEARANCE || chat_control_count(v->phase) == 3)) {
    if (X.page == CHAT) {
      if (phase_changed || link_changed) {
        lv_label_set_text(X.badge, phase_name(v->phase));
        lv_label_set_text(X.caption[0], primary_action(v->phase));
      }
      if (detail_changed || (official && phase_changed)) message_text(v->detail);
    } else if (art_changed) {
      lv_label_set_text_fmt(X.badge, "%02u / 03", v->avatar + 1);
    }
    if (X.portrait && (art_changed || phase_changed)) {
      if (art_changed) X.frame = COMPANION_FACE_COUNT;
      motion(X.motion);
      lv_timer_reset(X.motion);
    }
    return;
  }
  render();
}
void ui_xiaozhi_setting_result(bool saved) {
  if (!X.root) return;
  X.setting_error = !saved;
  if (value_page() || X.page == INTERRUPT_MODE) {
    if (saved) {
      X.selection = settings_menu();
      X.page = MENU;
    }
    render();
  }
}
void ui_xiaozhi_set_installer_status(xz_installer_status_t state) {
  if (XZ_INSTALLER_ENTRY_ENABLED && X.root && X.page == INSTALL_GUIDE && X.installer_state != state) {
    X.installer_state = state;
    render();
  }
}
static ui_xz_action_t begin_update_check(void) {
  X.page = UPDATE_PAGE;
  X.selection = 0;
  X.waiting_for_update = true;
  X.view.phase = XZ_BOOT; // Show progress until the worker publishes this check's status.
  render();
  return UI_XZ_UPDATE;
}
ui_xz_action_t ui_xiaozhi_key(ui_play_key_t key, unsigned *avatar) {
  if (!X.root)
    return UI_XZ_NONE;
  if (key == UI_PLAY_UP_HOLD)
    return XZ_INSTALLER_ENTRY_ENABLED && X.page == INSTALL_GUIDE && X.installer_state == XZ_INSTALLER_READY ? UI_XZ_ENTER_INSTALLER : UI_XZ_NONE;
  if (X.page == UPDATE_PAGE) {
    if (X.view.phase == XZ_INSTALLING_UPDATE) return UI_XZ_NONE;
    bool result = X.view.phase == XZ_UPDATE_RESULT || X.view.phase == XZ_ERROR;
    if (result && (key == UI_PLAY_UP || key == UI_PLAY_DOWN)) {
      select_item(1 - X.selection);
      return UI_XZ_NONE;
    }
    if (key == UI_PLAY_BACK || (key == UI_PLAY_OK && (!result || X.selection == 1))) {
      X.page = MENU;
      X.selection = menu_row(MENU_UPDATE);
      render();
      return UI_XZ_UPDATE_BACK;
    }
    if (key == UI_PLAY_OK && result) return begin_update_check();
    return UI_XZ_NONE;
  }
  if (XZ_INSTALLER_ENTRY_ENABLED && X.page == INSTALL_GUIDE) {
    if (key == UI_PLAY_OK && X.installer_state != XZ_INSTALLER_READY && X.installer_state != XZ_INSTALLER_CHECKING) {
      X.installer_state = XZ_INSTALLER_CHECKING;
      render();
      return UI_XZ_CHECK_INSTALLER;
    }
    if (key == UI_PLAY_DOWN || key == UI_PLAY_BACK) {
      X.page = X.installer_from_welcome ? CHAT : MENU;
      X.selection = X.installer_from_welcome ? 0 : menu_row(MENU_INSTALL);
      render();
    }
    return UI_XZ_NONE;
  }
  if (XZ_INSTALLER_ENTRY_ENABLED && X.page == CHAT && X.view.phase == XZ_WELCOME && key == UI_PLAY_BACK) {
    X.page = INSTALL_GUIDE;
    X.installer_from_welcome = true;
    X.installer_state = XZ_INSTALLER_CHECKING;
    render();
    return UI_XZ_CHECK_INSTALLER;
  }
  if (X.page == CHAT && (X.view.phase == XZ_BOOT || X.view.phase == XZ_WELCOME))
    return X.view.phase == XZ_WELCOME && key == UI_PLAY_OK ? UI_XZ_BEGIN_SETUP : UI_XZ_NONE;
  if (key == UI_PLAY_BACK) {
    if (X.page == CHAT && X.view.restart_required) return UI_XZ_NONE;
    unsigned previous = X.page;
    bool cancel_brightness = previous == BRIGHTNESS;
    unsigned menu = settings_menu();
    X.page = value_page() || previous == INTERRUPT_MODE || previous == HELP ||
             previous == CHAT ? MENU : CHAT;
    X.selection = previous == VOLUME || previous == BRIGHTNESS || previous == SLEEP_TIME || previous == INTERRUPT_MODE ? menu :
                  previous == HELP ? menu_row(MENU_AGENT) : previous == APPEARANCE ? 1 : 0;
    X.setting_error = false;
    render();
    return cancel_brightness ? UI_XZ_BRIGHTNESS_CANCEL : UI_XZ_NONE;
  }
  if (value_page()) {
    unsigned before = X.edit_volume;
    if (X.page == SLEEP_TIME && (key == UI_PLAY_UP || key == UI_PLAY_DOWN)) {
      static const unsigned minutes[] = {0, 1, 3, 5, 10, 15, 30, 60};
      if (key == UI_PLAY_UP) {
        X.edit_volume = 0;
        for (unsigned i = 0; i < sizeof minutes / sizeof minutes[0]; i++)
          if (minutes[i] > before) { X.edit_volume = minutes[i]; break; }
      } else {
        X.edit_volume = 60;
        for (unsigned i = sizeof minutes / sizeof minutes[0]; i > 0; i--)
          if (minutes[i-1] < before) { X.edit_volume = minutes[i-1]; break; }
      }
    } else if (key == UI_PLAY_UP) X.edit_volume = X.edit_volume >= 95 ? 100 : X.edit_volume + 5;
    else if (key == UI_PLAY_DOWN) {
      unsigned minimum = X.page == BRIGHTNESS ? 10 : 0;
      X.edit_volume = X.edit_volume <= minimum + 5 ? minimum : X.edit_volume - 5;
    }
    else if (key == UI_PLAY_OK) {
      *avatar = X.edit_volume;
      X.setting_error = false;
      return X.page == BRIGHTNESS ? UI_XZ_BRIGHTNESS : X.page == SLEEP_TIME ? UI_XZ_SLEEP : UI_XZ_VOLUME;
    }
    if (X.edit_volume != before) {
      if (X.page == SLEEP_TIME) { render(); return UI_XZ_NONE; }
      lv_label_set_text_fmt(X.volume_value, "%u", X.edit_volume);
      lv_bar_set_value(X.volume_bar, X.edit_volume, LV_ANIM_OFF);
      if (X.page == BRIGHTNESS) { *avatar = X.edit_volume; return UI_XZ_BRIGHTNESS_PREVIEW; }
    }
    return UI_XZ_NONE;
  }
  if (X.page == INTERRUPT_MODE) {
    if (key == UI_PLAY_UP || key == UI_PLAY_DOWN) {
      select_item((X.selection + (key == UI_PLAY_UP ? 2 : 1)) % 3);
      return UI_XZ_NONE;
    }
    else if (key == UI_PLAY_OK) {
      unsigned selected = X.selection;
      X.setting_error = false;
      if (selected < 2 && (selected == 1) != X.view.natural_interrupt) {
        *avatar = selected;
        return UI_XZ_INTERRUPT_MODE;
      }
      X.page = MENU; X.selection = menu_row(MENU_INTERRUPT);
    }
    render(); return UI_XZ_NONE;
  }
  if (X.page == APPEARANCE) {
    if (key == UI_PLAY_UP || key == UI_PLAY_DOWN) {
      *avatar = (X.view.avatar + (key==UI_PLAY_UP ? XZ_AVATARS-1 : 1)) % XZ_AVATARS;
      return UI_XZ_AVATAR;
    }
    if (key == UI_PLAY_OK) {
      X.page = CHAT;
      X.selection = 1;
      render();
    }
    return UI_XZ_NONE;
  }
  if (X.page == HELP) {
    if (key == UI_PLAY_OK) {
      X.page = MENU;
      X.selection = menu_row(MENU_AGENT);
      render();
    }
    return UI_XZ_NONE;
  }
  if (X.page == CHAT && X.view.phase == XZ_RADIO) {
    if (key == UI_PLAY_UP) return UI_XZ_RADIO_NEXT;
    if (key == UI_PLAY_DOWN || key == UI_PLAY_OK) return UI_XZ_TALK;
    return UI_XZ_NONE;
  }
  unsigned count = X.page == MENU ? MENU_COUNT : chat_control_count(X.view.phase);
  if (key == UI_PLAY_UP || key == UI_PLAY_DOWN) {
    select_item((X.selection + (key == UI_PLAY_UP ? count - 1 : 1)) % count);
    return UI_XZ_NONE;
  }
  else if (key == UI_PLAY_OK) {
    if (X.page == MENU) {
      unsigned s = item_at(X.selection)->action;
      X.selection = 0;
      X.setting_error = false;
      if (s == MENU_CITYFM) return UI_XZ_CITYFM;
      if (s == MENU_UPDATE) return begin_update_check();
      if (XZ_INSTALLER_ENTRY_ENABLED && s == MENU_INSTALL) {
        X.page = INSTALL_GUIDE;
        X.installer_from_welcome = false;
        X.installer_state = XZ_INSTALLER_CHECKING;
        render();
        return UI_XZ_CHECK_INSTALLER;
      }
      X.page = s == MENU_VOLUME ? VOLUME : s == MENU_BRIGHTNESS ? BRIGHTNESS :
               s == MENU_SLEEP ? SLEEP_TIME : s == MENU_INTERRUPT ? INTERRUPT_MODE :
               s == MENU_AGENT ? HELP : CHAT;
      if (s == MENU_BRIGHTNESS) X.edit_volume = saved_brightness;
      if (s == MENU_SLEEP) X.edit_volume = saved_sleep_minutes;
      if (s == MENU_VOLUME) X.edit_volume = X.view.volume <= 100 ? X.view.volume : 100;
      if (s == MENU_INTERRUPT) X.selection = X.view.natural_interrupt ? 1 : 0;
      render();
      return s == MENU_WIFI ? UI_XZ_WIFI : UI_XZ_NONE;
    }
    if (X.selection == count - 1) {
      X.page = MENU;
      X.selection = 0;
    } else if (X.selection == 1) {
      X.page = APPEARANCE;
    } else if (X.view.phase == XZ_RECONNECT_WIFI)
      return UI_XZ_WIFI;
    else if (X.view.phase == XZ_SETUP)
      return UI_XZ_CANCEL_SETUP;
    else if (X.view.phase == XZ_BIND)
      return UI_XZ_RETRY;
    else if (X.view.phase == XZ_ERROR || X.view.phase == XZ_OFF)
      return X.view.restart_required ? UI_XZ_RESTART_DEVICE : UI_XZ_RETRY;
    else if (X.view.phase == XZ_STANDBY) return UI_XZ_RESUME;
    else if (count == 3)
      return X.view.phase == XZ_SPEAK || X.view.phase == XZ_THINK ? UI_XZ_INTERRUPT : UI_XZ_TALK;
  }
  render();
  return UI_XZ_NONE;
}
void ui_xiaozhi_close(void) {
  if (!X.root)
    return;
  if (X.motion)
    lv_timer_delete(X.motion);
  lv_screen_load(X.previous);
  lv_obj_delete(X.root);
  memset(&X, 0, sizeof X);
}
