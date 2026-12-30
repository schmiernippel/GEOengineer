#pragma once

#include <furi.h>
#include "helpers/ws_tx_encoder.h"
#include "helpers/radio_device_loader.h"
#include <lib/subghz/devices/devices.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/scene_manager.h>
#include <gui/modules/variable_item_list.h>
#include <gui/modules/text_input.h>
#include <gui/modules/widget.h>
#include <notification/notification_messages.h>

#define WS_TX_MAX_PULSES 3072
#define WS_TX_INPUT_BUF_LEN 24

typedef enum {
    WsTxViewEdit = 0,
    WsTxViewTextInput,
    WsTxViewSend,
} WsTxViewId;

typedef enum {
    WsTxSceneEdit = 0,
    WsTxSceneSend,
    WsTxSceneCount,
} WsTxSceneId;

typedef enum {
    WsEditInputNone = 0,
    WsEditInputTemp,
    WsEditInputHumidity,
    WsEditInputSensorId,
    WsEditInputWind,
    WsEditInputRain,
    WsEditInputFreq,
    WsEditInputInterval,
} WsEditInputTarget;

typedef enum {
    WsEditEventRebuild = 1,
    WsTxEventIntervalTick = 2,
} WsEditCustomEvent;

typedef enum {
    WsRadioAuto = 0, /* prefer external CC1101 if connected, else internal */
    WsRadioExt = 1,  /* require external CC1101 (error if missing) */
    WsRadioInt = 2,  /* force internal CC1101 */
} WsRadioMode;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    NotificationApp* notifications;
    VariableItemList* edit_list;
    TextInput* text_input;
    Widget* tx_widget;
    const SubGhzDevice* radio_device;

    VariableItem* edit_protocol_item;
    VariableItem* edit_msg_type_item;
    VariableItem* edit_temp_item;
    VariableItem* edit_hum_item;
    VariableItem* edit_wind_item;
    VariableItem* edit_wind_dir_item;
    VariableItem* edit_rain_item;
    VariableItem* edit_ch_item;
    VariableItem* edit_id_item;
    VariableItem* edit_batt_item;
    VariableItem* edit_btn_item;
    VariableItem* edit_freq_item;
    VariableItem* edit_rep_item;
    VariableItem* edit_interval_item;
    VariableItem* edit_radio_item;

    int8_t idx_msg_type;
    int8_t idx_temp;
    int8_t idx_hum;
    int8_t idx_wind;
    int8_t idx_wind_dir;
    int8_t idx_rain;
    int8_t idx_ch;
    int8_t idx_id;
    int8_t idx_batt;
    int8_t idx_btn;
    int8_t idx_freq;
    int8_t idx_rep;
    int8_t idx_interval;
    int8_t idx_radio;
    int8_t idx_send;
    uint8_t edit_restore_idx;

    char text_input_buf[WS_TX_INPUT_BUF_LEN];
    WsEditInputTarget edit_input_target;
    bool text_input_owned;

    WsTxPacket packet;
    WsTxEncodedFrame frame;
    uint32_t frequency_hz; /* 0 = use protocol default (433.92 MHz) */
    uint8_t repeats;
    uint32_t interval_sec; /* 0 = single shot (off), 1..86400 = auto-repeat interval */
    WsRadioMode radio_mode;

    int32_t pulse_buf[WS_TX_MAX_PULSES];
    size_t pulse_count;
    size_t pulse_index;
    bool tx_active;
    const SubGhzDevice* tx_active_device;
    bool tx_is_ext;
    bool tx_dev_owned;
    bool tx_otg_owned;
    FuriTimer* tx_interval_timer;
    uint32_t tx_next_tick;
    uint32_t tx_burst_count;
    uint32_t tx_last_countdown_sec;
    char tx_status_buf[128];
} WeatherStationTxApp;
