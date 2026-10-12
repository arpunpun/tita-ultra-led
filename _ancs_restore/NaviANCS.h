#pragma once
#include <Arduino.h>
#include <NimBLEDevice.h>

enum TurnAction {
    TURN_NONE = 0,
    TURN_STRAIGHT,      // 直行
    TURN_LEFT,          // 左轉
    TURN_RIGHT,         // 右轉
    TURN_LEFT_FRONT,    // 靠左 / 左前方
    TURN_RIGHT_FRONT,   // 靠右 / 右前方
    TURN_U_TURN,        // 掉頭
    TURN_ROUNDABOUT,    // 環島
    TURN_DESTINATION    // 到達目的地
};

struct NaviInfo {
    bool isNavigating;
    TurnAction action;
    int distanceMeters;
    char distanceText[16];   // 如 "350m" 或 "1.2km"
    char roadName[64];       // 如 "深南大道"
    int speedLimit;          // 限速值
    uint32_t lastUpdateMs;
};

class NaviANCS {
public:
    void begin();
    NaviInfo getNaviInfo();
    bool isConnected();
};

extern NaviANCS g_NaviANCS;

// §62g：導航測試注入（除錯指令 ~N 專用，枱架閉環超速橘色 tile 用）。
// 走生產同一路徑 parseAmapNotification（固定「直行＋限速60」文字），
// 5 秒 ANCS 保鮮計時自然過期回落（NaviANCS.cpp:673），測試態自清洗，唔需要 off 指令。
void naviANCSInjectTestNotification();
