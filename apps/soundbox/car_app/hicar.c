/*
 * HiCar 普通回连的调用顺序
 * 1. bt.c 在经典蓝牙连上后等 6 秒，再调用 hicar_auto_reconnect_start() 请求 FE35。
 * 2. wifi_cp_aa_interface.c 用连接回调上报实际通道号，用收发回调判断谁先发包。
 * 3. 海奇先发且手机回包时，给手机 1 秒建立 FE36。到期仍未连上才主动请求一次。
 * 4. 手机先发时沿用手机的建链流程。通道建立后，具体的认证报文由海奇和手机处理。
 */
#include "system/includes.h"
#include "app_config.h"
#include "bt_common.h"
#include "btstack/avctp_user.h"
#include "app_main.h"

/* =========================== HiCar 专用 UUID 定义 =========================== */
// HiCar FE35 服务 UUID（业务含义由海奇 SDK 管理） (0xFE35)
#ifndef HICAR_FE35_UUID_128
#define HICAR_FE35_UUID_128 {0x00, 0x00, 0xFE, 0x35, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB}
#endif

// HiCar FE36 服务 UUID（业务含义由海奇 SDK 管理） (0xFE36)
#ifndef HICAR_FE36_UUID_128
#define HICAR_FE36_UUID_128 {0x00, 0x00, 0xFE, 0x36, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB}
#endif

// 蓝牙 128-bit 服务类型标识符
#ifndef BT_SERVICE_UUID_128
#define BT_SERVICE_UUID_128 0x07
#endif
extern u8 hfp_ignore_income_connect;
/* =========================== 外部函数声明 =========================== */
// 注册 SDP RFCOMM 通道 UUID 到蓝牙协议栈
extern int BTSrv_IF_regSdpRfcommUuid(u8 *pbUuid, int sdUuidLen);
// 设置本地蓝牙服务列表中的自定义 UUID
extern int BTSrv_IF_Srv_setLocalUuid(int eUuidType, unsigned char len, unsigned char *pUuid);
// 通过指定 UUID 向目标设备发起 RFCOMM 连接
extern int RFCOMM_IF_connect(u8 *pstBtAddr, unsigned char *pbUUID, int dUUIDLen);
// 断开指定本地 RFCOMM 通道
extern int RFCOMM_IF_disconnect(u8 *pstBtAddr, int pHandle);
// 协议栈命令准备与发送接口
extern u32 user_send_cmd_prepare(USER_CMD_TYPE cmd, u16 param_len, u8 *param);

/* =========================== 全局常量定义 =========================== */
static const u8 hicar_fe35_uuid_128[16] = HICAR_FE35_UUID_128; // 存储 128 位 FE35 数据 UUID
static const u8 hicar_fe36_uuid_128[16] = HICAR_FE36_UUID_128; // 存储 128 位 FE36 认证 UUID

/* L&L_AI：调试打印统一开关，设为 0 可关闭本文件打印。 */
#ifndef HICAR_RECONNECT_DEBUG
#define HICAR_RECONNECT_DEBUG 1
#endif
#if HICAR_RECONNECT_DEBUG
#define HICAR_LOG(...) printf(__VA_ARGS__)
#else
#define HICAR_LOG(...) ((void)0)
#endif

/* 从收到第一份 FE35 回包开始计时，单位为毫秒。设为 0 只关闭 FE36 补连。 */
#ifndef HICAR_FE36_GRACE_MS
#define HICAR_FE36_GRACE_MS 1000
#endif

extern void hicar_bt_reconnect_delay_cancel(void);
extern u8 BT_CONNCTION_FLAG;
extern u8 phone_addr_temp1[6];

static u8 hicar_remote_addr[6];  /* 本轮请求的目标手机，定时器到期后与当前地址核对。 */
static u8 fe35_id;               /* 从 UUID 映射得到的本地通道号，不能用日志里的 channel 代替。 */
static u16 fe36_timer;           /* 一次性补连定时器，0 表示当前没有等待中的任务。 */
static u32 session;              /* 每次停止时递增，旧定时器携带的序号随之失效。 */

/* stage 只描述补连任务的进度。即使两个通道都已连上，任务也会回到 HC_IDLE。 */
static enum {
    HC_IDLE,        /* 无需主动补连。 */
    HC_WAIT_FE35,   /* 已准备请求 FE35，等待 RFCOMM 连接成功的回调。 */
    HC_WAIT_HOST,   /* FE35 已连，等首包判定是海奇先发还是手机先发。 */
    HC_WAIT_PHONE,  /* 海奇先发，等手机在同一个 FE35 通道上回包。 */
    HC_WAIT_FE36    /* 已收到回包，等待手机建立 FE36 或补连定时器到期。 */
} stage;

/* 撤销 bt.c 的 6 秒启动任务和本文件的 1 秒补连任务，保留已经建立的蓝牙通道。 */
void hicar_reconnect_stop(void)
{
    ++session;
    stage = HC_IDLE;
    hicar_bt_reconnect_delay_cancel();
    if (fe36_timer) {
        sys_timeout_del(fe36_timer);
        fe36_timer = 0;
        HICAR_LOG("[HiCar] FE36 fallback canceled\n");
    }
    memset(hicar_remote_addr, 0, sizeof(hicar_remote_addr));
}

static void hicar_start(u8 *addr, u8 automatic)
{
    /* 开始新一轮前先清理旧会话，防止旧回调向新手机发起连接。 */
    hicar_reconnect_stop();
    if (!addr || reconnect_mgr.type != CONNECTIONMODE_Hicar) {
        return;
    }
    memcpy(hicar_remote_addr, addr, sizeof(hicar_remote_addr));
#if HICAR_FE36_GRACE_MS > 0
    if (automatic) {
        stage = HC_WAIT_FE35;
    }
#endif
    HICAR_LOG("[HiCar] request FE35, auto=%u\n", automatic);
    /* 返回 0 表示本地已提交请求。实际建链结果要看 hicar_rfcomm_connected()。 */
    if (RFCOMM_IF_connect(hicar_remote_addr, (u8 *)hicar_fe35_uuid_128, 16)) {
        stage = HC_IDLE;
    }
}

/* 海奇通过 0xD5 或 0xFA 触发的回连走这个入口，只请求 FE35。 */
void hicar_reconnect_start(u8 *addr)
{
    hicar_start(addr, 0);
}

/* 仅普通自动回连允许补连 FE36。这里的 automatic 指本地触发来源。 */
void hicar_auto_reconnect_start(u8 *addr)
{
    hicar_start(addr, 1);
}

/* SDP 查询未找到 FE35 时结束等待，避免把下一次手机主动接入误当成本轮回连。 */
void hicar_fe35_sdp_failed(void)
{
    if (stage == HC_WAIT_FE35) {
        stage = HC_IDLE;
    }
}

void hicar_rfcomm_connected(u8 local_id, u8 is_fe35)
{
    HICAR_LOG("[HiCar] %s connected, local_id=0x%02X\n", is_fe35 ? "FE35" : "FE36", local_id);
    /* 仅本轮等待中的 FE35 需要继续判断首包方向。 */
    if (is_fe35 && stage == HC_WAIT_FE35) {
        fe35_id = local_id;
        stage = HC_WAIT_HOST;
    } else {
        /* FE36 已连时撤销补连。手机提前接入 FE35 时也要撤销 6 秒启动任务。 */
        hicar_reconnect_stop();
    }
}

static void hicar_fe36_timeout(void *priv)
{
    /* 已排队的旧回调不能清掉新会话的定时器。 */
    if ((u32)priv != session || stage != HC_WAIT_FE36) {
        return;
    }
    /* 先结束等待。即使这次请求失败，后续数据也不会触发重复补连。 */
    fe36_timer = 0;
    stage = HC_IDLE;
    /* 等待期间可能切换模式、断开经典蓝牙或换了手机，三种情况都要退出。 */
    if (reconnect_mgr.type != CONNECTIONMODE_Hicar || !BT_CONNCTION_FLAG ||
        memcmp(phone_addr_temp1, hicar_remote_addr, sizeof(hicar_remote_addr))) {
        return;
    }
    HICAR_LOG("[HiCar] request FE36 once after FE35 reply\n");
    if (RFCOMM_IF_connect(hicar_remote_addr, (u8 *)hicar_fe36_uuid_128, 16)) {
        HICAR_LOG("[HiCar] FE36 request rejected locally\n");
    }
}

/*
 * from_phone 为 0 表示海奇下发数据，为 1 表示收到手机的数据。
 * 这里只看通道号和收发方向，不解析认证内容。第一份回包也不代表认证已通过。
 */
void hicar_rfcomm_data(u8 local_id, u8 from_phone)
{
    if (local_id != fe35_id) {
        return;
    }
    if (stage == HC_WAIT_HOST) {
        /* 手机首发时按原流程等待手机接入，避免两端同时发起。 */
        stage = from_phone ? HC_IDLE : HC_WAIT_PHONE;
    } else if (stage == HC_WAIT_PHONE && from_phone) {
        /* 在首个回包处启动一次，后续回包不会重置计时。priv 保存当前会话序号。 */
        stage = HC_WAIT_FE36;
        fe36_timer = sys_timeout_add((void *)session, hicar_fe36_timeout,
                                     HICAR_FE36_GRACE_MS);
        if (!fe36_timer) {
            stage = HC_IDLE;
            HICAR_LOG("[HiCar] FE36 timer unavailable\n");
        } else {
            HICAR_LOG("[HiCar] wait %u ms for FE36\n", HICAR_FE36_GRACE_MS);
        }
    }
}
