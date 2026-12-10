#pragma once
// GiraOS Elite v4.7.1 — Tabelas de rastreamento legivel da UI para a Caixa-Preta (flightlog).
// Converte enums de Hit, Popup, Overlay, SystemScreen, Key e acoes do menu em nomes legiveis
// e detecta controles de janela de fundo (para capturar cliques que vazam atras de modais).

#include "../kernel/flight_log.hpp"
#include "widgets.hpp"

namespace uitrace {

inline const char* key_name(Key k) noexcept {
    switch (k) {
        case Key::NONE:      return "NONE";
        case Key::CHAR:      return "CHAR";
        case Key::ENTER:     return "ENTER";
        case Key::TAB:       return "TAB";
        case Key::ESC:       return "ESC";
        case Key::BACKSPACE: return "BACKSPACE";
        case Key::DEL:       return "DEL";
        case Key::UP:        return "UP";
        case Key::DOWN:      return "DOWN";
        case Key::LEFT:      return "LEFT";
        case Key::RIGHT:     return "RIGHT";
        case Key::HOME:      return "HOME";
        case Key::END:       return "END";
        case Key::PGUP:      return "PGUP";
        case Key::PGDN:      return "PGDN";
        case Key::F1:        return "F1";
        case Key::F2:        return "F2";
        case Key::F3:        return "F3";
        case Key::F4:        return "F4";
        case Key::F5:        return "F5";
        case Key::F6:        return "F6";
        case Key::F7:        return "F7";
        case Key::F8:        return "F8";
        case Key::F9:        return "F9";
        case Key::F10:       return "F10";
        case Key::F11:       return "F11";
        case Key::F12:       return "F12";
        case Key::SUPER:     return "SUPER";
        case Key::INSERT:    return "INSERT";
    }
    return "UNKNOWN_KEY";
}

inline const char* hit_name(Hit h) noexcept {
    switch (h) {
        case Hit::NONE:               return "NONE";
        case Hit::DOCK:               return "DOCK";
        case Hit::WIN_TITLE:          return "WIN_TITLE";
        case Hit::WIN_CLOSE:          return "WIN_CLOSE";
        case Hit::WIN_MIN:            return "WIN_MIN";
        case Hit::WIN_MAX:            return "WIN_MAX";
        case Hit::WIN_BODY:           return "WIN_BODY";
        case Hit::WIN_RESIZE:         return "WIN_RESIZE";
        case Hit::EXP_SIDE:           return "EXP_SIDE";
        case Hit::EXP_ROW:            return "EXP_ROW";
        case Hit::EXP_UP:             return "EXP_UP";
        case Hit::EXP_NEW:            return "EXP_NEW";
        case Hit::EXP_MKDIR:          return "EXP_MKDIR";
        case Hit::EXP_DEL:            return "EXP_DEL";
        case Hit::EXP_OPEN:           return "EXP_OPEN";
        case Hit::EXP_BACK:           return "EXP_BACK";
        case Hit::EXP_FWD:            return "EXP_FWD";
        case Hit::EXP_VIEW:           return "EXP_VIEW";
        case Hit::EXP_SEARCH:         return "EXP_SEARCH";
        case Hit::EXP_SORT:           return "EXP_SORT";
        case Hit::TM_ROW:             return "TM_ROW";
        case Hit::TM_NEW:             return "TM_NEW";
        case Hit::TM_KILL:            return "TM_KILL";
        case Hit::TM_PAUSE:           return "TM_PAUSE";
        case Hit::TM_TAB:             return "TM_TAB";
        case Hit::TM_SORT:            return "TM_SORT";
        case Hit::TERM_BODY:          return "TERM_BODY";
        case Hit::LOCK_BTN:           return "LOCK_BTN";
        case Hit::LOCK_FIELD:         return "LOCK_FIELD";
        case Hit::OVERLAY_BG:         return "OVERLAY_BG";
        case Hit::OVERLAY_BODY:       return "OVERLAY_BODY";
        case Hit::OVERLAY_CLOSE:      return "OVERLAY_CLOSE";
        case Hit::APP_ICON:           return "APP_ICON";
        case Hit::ARC_EXTRACT:        return "ARC_EXTRACT";
        case Hit::ARC_RUN:            return "ARC_RUN";
        case Hit::MENUBAR_LOGO:       return "MENUBAR_LOGO";
        case Hit::MENUBAR_MENU:       return "MENUBAR_MENU";
        case Hit::MENU_ITEM:          return "MENU_ITEM";
        case Hit::MENU_BG:            return "MENU_BG";
        case Hit::STATUS_CC:          return "STATUS_CC";
        case Hit::STATUS_CLOCK:       return "STATUS_CLOCK";
        case Hit::STATUS_NET:         return "STATUS_NET";
        case Hit::STATUS_VOL:         return "STATUS_VOL";
        case Hit::STATUS_SEARCH:      return "STATUS_SEARCH";
        case Hit::STATUS_POWER:       return "STATUS_POWER";
        case Hit::STATUS_REC:         return "STATUS_REC";
        case Hit::STATUS_BT:          return "STATUS_BT";
        case Hit::STATUS_GIRALINK:    return "STATUS_GIRALINK";
        case Hit::DOCK_START:         return "DOCK_START";
        case Hit::DOCK_SEARCH:        return "DOCK_SEARCH";
        case Hit::DOCK_SEARCH_TAB:    return "DOCK_SEARCH_TAB";
        case Hit::DOCK_SEARCH_WEB:    return "DOCK_SEARCH_WEB";
        case Hit::START_APP:          return "START_APP";
        case Hit::START_FILE:         return "START_FILE";
        case Hit::START_POWER:        return "START_POWER";
        case Hit::START_USER:         return "START_USER";
        case Hit::START_SEARCH:       return "START_SEARCH";
        case Hit::START_ALL:          return "START_ALL";
        case Hit::POWER_ITEM:         return "POWER_ITEM";
        case Hit::SPOT_RESULT:        return "SPOT_RESULT";
        case Hit::SPOT_BOX:           return "SPOT_BOX";
        case Hit::CC_TILE:            return "CC_TILE";
        case Hit::CC_SLIDER:          return "CC_SLIDER";
        case Hit::CC_ACCENT:          return "CC_ACCENT";
        case Hit::CC_MEDIA:           return "CC_MEDIA";
        case Hit::CC_WALL:            return "CC_WALL";
        case Hit::CC_POWER:           return "CC_POWER";
        case Hit::SNAP_ZONE:          return "SNAP_ZONE";
        case Hit::DESK_SWITCH:        return "DESK_SWITCH";
        case Hit::DESK_ADD:           return "DESK_ADD";
        case Hit::CTX_ITEM:           return "CTX_ITEM";
        case Hit::ALTTAB_ITEM:        return "ALTTAB_ITEM";
        case Hit::APP:                return "APP";
        case Hit::DESKTOP_BG:         return "DESKTOP_BG";
        case Hit::NOTIF:              return "NOTIF";
        case Hit::TASKVIEW_WIN:       return "TASKVIEW_WIN";
        case Hit::CAL_DAY:            return "CAL_DAY";
        case Hit::CLIP_ITEM:          return "CLIP_ITEM";
        case Hit::CLIP_PIN:           return "CLIP_PIN";
        case Hit::CLIP_CLEAR:         return "CLIP_CLEAR";
        case Hit::WIFI_TOGGLE:        return "WIFI_TOGGLE";
        case Hit::WIFI_REFRESH:       return "WIFI_REFRESH";
        case Hit::WIFI_NET_CLICK:     return "WIFI_NET_CLICK";
        case Hit::WIFI_SAVED_CONNECT: return "WIFI_SAVED_CONNECT";
        case Hit::WIFI_SAVED_FORGET:  return "WIFI_SAVED_FORGET";
        case Hit::WIFI_PASS_OK:       return "WIFI_PASS_OK";
        case Hit::WIFI_PASS_CANCEL:   return "WIFI_PASS_CANCEL";
        case Hit::WIFI_DISCONNECT:    return "WIFI_DISCONNECT";
        case Hit::WIFI_SAVED_AUTO:    return "WIFI_SAVED_AUTO";
        case Hit::WIFI_PASS_SHOW:     return "WIFI_PASS_SHOW";
        case Hit::BT_TOGGLE:          return "BT_TOGGLE";
        case Hit::BT_REFRESH:         return "BT_REFRESH";
        case Hit::BT_PAIR_CLICK:      return "BT_PAIR_CLICK";
        case Hit::BT_PAN_TOGGLE:      return "BT_PAN_TOGGLE";
        case Hit::BT_REMOVE:          return "BT_REMOVE";
        case Hit::BT_SSP_ACCEPT:      return "BT_SSP_ACCEPT";
        case Hit::BT_SSP_REJECT:      return "BT_SSP_REJECT";
        case Hit::PAGE_BACK:          return "PAGE_BACK";
        case Hit::PAGE_OPEN:          return "PAGE_OPEN";
        case Hit::PAGE_WIFI_DLG_AUTO: return "PAGE_WIFI_DLG_AUTO";
        case Hit::PAGE_BT_DISCONNECT: return "PAGE_BT_DISCONNECT";
        case Hit::PAGE_WIFI_WPS_PBC:  return "PAGE_WIFI_WPS_PBC";
        case Hit::PAGE_WIFI_WPS_PIN:  return "PAGE_WIFI_WPS_PIN";
        case Hit::PAGE_WIFI_WPS_GENPIN: return "PAGE_WIFI_WPS_GENPIN";
        case Hit::PAGE_WIFI_HIDDEN:   return "PAGE_WIFI_HIDDEN";
        case Hit::PAGE_WIFI_FIELD_SSID: return "PAGE_WIFI_FIELD_SSID";
        case Hit::PAGE_WIFI_FIELD_PASS: return "PAGE_WIFI_FIELD_PASS";
    }
    return "UNKNOWN_HIT";
}

// Verdadeiro quando o alvo pertence a uma janela de fundo (nunca deveria receber clique com modal aberto).
inline bool is_background_window_hit(Hit h) noexcept {
    switch (h) {
        case Hit::WIN_TITLE:
        case Hit::WIN_CLOSE:
        case Hit::WIN_MIN:
        case Hit::WIN_MAX:
        case Hit::WIN_BODY:
        case Hit::WIN_RESIZE:
        case Hit::APP:
        case Hit::TERM_BODY:
        case Hit::EXP_SIDE:
        case Hit::EXP_ROW:
        case Hit::EXP_UP:
        case Hit::EXP_NEW:
        case Hit::EXP_MKDIR:
        case Hit::EXP_DEL:
        case Hit::EXP_OPEN:
        case Hit::EXP_BACK:
        case Hit::EXP_FWD:
        case Hit::EXP_VIEW:
        case Hit::EXP_SEARCH:
        case Hit::EXP_SORT:
        case Hit::TM_ROW:
        case Hit::TM_NEW:
        case Hit::TM_KILL:
        case Hit::TM_PAUSE:
        case Hit::TM_TAB:
        case Hit::TM_SORT:
            return true;
        default:
            return false;
    }
}

} // namespace uitrace
