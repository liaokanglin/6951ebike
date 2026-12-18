#ifndef SOUNDBOX_AEC_PROFILES_H
#define SOUNDBOX_AEC_PROFILES_H

#include "aec_user.h"

/* 0：使用以下两套参数。1：两条通话路径共用 cfg_tool.bin，读取失败回退各自代码值。 */
#ifndef AEC_USE_CFG_BIN
#define AEC_USE_CFG_BIN 0
#endif

/* CarPlay / IIS：20261217_164314。IIS 的播放音量由原 LINEIN 链路管理。 */
static const AEC_CONFIG aec_iis_profile = {
    .mic_again = 6, .dac_again = 22,
    .aec_mode = AEC_MODE_ADVANCE | AGC_EN, .ul_eq_en = 1,
    /* AGC：单端、双端讲话 */
    .ndt_fade_in = 1.3f, .ndt_fade_out = 1.3f,
    .dt_fade_in = 1.3f, .dt_fade_out = 1.3f,
    .ndt_max_gain = 6.f, .ndt_min_gain = 3.f, .ndt_speech_thr = -50.f,
    .dt_max_gain = 12.f, .dt_min_gain = 0.f, .dt_speech_thr = -40.f,
    .echo_present_thr = -70.f,
    /* AEC、NLP、NS */
    .aec_dt_aggress = 1.f, .aec_refengthr = -70.f,
    .es_aggress_factor = -3.f, .es_min_suppress = 4.f,
    .ans_aggress = 1.25f, .ans_suppress = 0.09f,
};

/* 蓝牙 eSCO：以 20261218_094053 为基线，仅加强残余回声压制。 */
static const AEC_CONFIG aec_bt_profile = {
    .mic_again = 3, .dac_again = 22,
    .aec_mode = AEC_MODE_ADVANCE | AGC_EN, .ul_eq_en = 1,
    /* AGC：单端、双端讲话 */
    .ndt_fade_in = 1.3f, .ndt_fade_out = 1.3f,
    .dt_fade_in = 1.3f, .dt_fade_out = 1.3f,
    .ndt_max_gain = 6.f, .ndt_min_gain = 3.f, .ndt_speech_thr = -50.f,
    .dt_max_gain = 12.f, .dt_min_gain = 0.f, .dt_speech_thr = -40.f,
    .echo_present_thr = -70.f,
    /* AEC、NLP、NS */
    .aec_dt_aggress = 1.f, .aec_refengthr = -70.f,
    /* NLP 前级越小、后级越大压制越强。原值 -3 / 4。 */
    .es_aggress_factor = -4.f, .es_min_suppress = 6.f,
    .ans_aggress = 1.25f, .ans_suppress = 0.09f,
};

#endif
