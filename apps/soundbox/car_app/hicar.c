/*
 * 海奇控制版由 0xFA 单独请求 FE35 或 FE36，手机主动接入和数据转发保持原样。
 * 以下流程只在 HICAR_HOST_CHANNEL_CONTROL 为 0 时启用。
 * 1. 本机先建立 FE35。手机先发数据时由手机继续建链，避免两端同时补连。
 * 2. 海奇先发时，优先等第二轮 FE35 请求和回复完成，再短暂等待手机建立 FE36。
 * 3. 未识别出第二轮报文时保留超时兜底。FE36 服务查询失败时允许有限次重试。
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

/* 从手机首次回复开始计算兜底时间。设为 0 可关闭主动补连，不影响 FE35。 */
#ifndef HICAR_FE36_GRACE_MS
#define HICAR_FE36_GRACE_MS 2000
#endif
/* 手机第二次回复后稍等，留出远端服务注册和手机主动建链的时间。 */
#define HICAR_FE36_AFTER_REPLY_MS 150
#define HICAR_FE36_RETRY_MS       500
#define HICAR_FE36_MAX_RETRIES    2   /* 不包括首次请求，最多共查询 3 次。 */

extern void hicar_bt_reconnect_delay_cancel(void);
extern u8 BT_CONNCTION_FLAG;
extern u8 phone_addr_temp1[6];

static u8 hicar_remote_addr[6];  /* 本轮请求的目标手机，定时器到期后与当前地址核对。 */
static u8 fe35_id;               /* 从 UUID 映射得到的本地通道号，不能用日志里的 channel 代替。 */
static u16 fe36_timer;           /* 一次性补连定时器，0 表示当前没有等待中的任务。 */
static u32 fe36_generation;      /* 每次撤销或换定时器时更新，防止旧回调抢先补连。 */
static u8 fe36_retries;          /* 本轮已安排的额外查询次数。 */

/* stage 只描述补连任务的进度。即使两个通道都已连上，任务也会回到 HC_IDLE。 */
static enum {
    HC_IDLE,        /* 无需主动补连。 */
    HC_WAIT_FE35,   /* 已准备请求 FE35，等待 RFCOMM 连接成功的回调。 */
    HC_WAIT_HOST,   /* FE35 已连，等首包判定是海奇先发还是手机先发。 */
    HC_WAIT_PHONE,  /* 海奇先发，等手机在同一个 FE35 通道上回包。 */
    HC_WAIT_HOST_2,  /* 手机已回复第一包，等待海奇发起第二轮交互。 */
    HC_WAIT_PHONE_2, /* 已看到海奇第二包，等待手机对应的回复。 */
    HC_WAIT_FE36,    /* 第二轮结束后的短延时，或 SDP 失败后的重试延时。 */
    HC_FE36_SDP      /* 已发起 FE36 查询，只在此状态处理查询结果。 */
} stage;

static void hicar_cancel_fe36_timer(void)
{
    /* 删除定时器时，旧回调可能已经排队。即使同一轮内换定时器也要更新序号。 */
    ++fe36_generation;
    if (fe36_timer) {
        sys_timeout_del(fe36_timer);
        fe36_timer = 0;
    }
}

/* 只取消未完成的补连任务，不主动断开已经建立的通道。 */
void hicar_reconnect_stop(void)
{
    stage = HC_IDLE;
    hicar_cancel_fe36_timer();
    fe36_retries = 0;
    hicar_bt_reconnect_delay_cancel();
    memset(hicar_remote_addr, 0, sizeof(hicar_remote_addr));
}

#if HICAR_HOST_CHANNEL_CONTROL
/* 选择字节只表示目标服务，实际 RFCOMM 通道号由 SDP 注册表映射。 */
int hicar_host_channel_connect(u8 selector)
{
    const u8 *uuid;
    if (selector > 1 || reconnect_mgr.type != CONNECTIONMODE_Hicar || !BT_CONNCTION_FLAG) {
        HICAR_LOG("[HiCar][FA] rejected selector=%u mode=%u bt=%u\n",
                  selector, reconnect_mgr.type, BT_CONNCTION_FLAG);
        return 1;
    }

    /* 保留已连通道。状态停在 HC_IDLE，FE35 回包和 FE36 查询失败都不会触发本地补连。 */
    hicar_reconnect_stop();
    uuid = selector ? hicar_fe36_uuid_128 : hicar_fe35_uuid_128;
    HICAR_LOG("[HiCar][FA] selector=%u request %s\n", selector, selector ? "FE36" : "FE35");
    return RFCOMM_IF_connect(phone_addr_temp1, (u8 *)uuid, 16);
}

/* 保留 bt.c 的调用接口，经典蓝牙连接成功后等待海奇指令。 */
void hicar_auto_reconnect_start(u8 *addr)
{
    (void)addr;
    HICAR_LOG("[HiCar][FA] wait for host command\n");
}
#else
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

/* 海奇触发回连时先请求 FE35，后续根据握手进度补连 FE36。 */
void hicar_reconnect_start(u8 *addr)
{
    hicar_start(addr, 1);
}

/* 蓝牙自动回连和海奇触发的回连使用相同的握手判断。 */
void hicar_auto_reconnect_start(u8 *addr)
{
    hicar_start(addr, 1);
}
#endif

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

/* 定时期间可能断开蓝牙、切换模式或更换手机。通道断开和 FE36 已连接都会调用 stop。 */
static u8 hicar_target_active(void)
{
    return reconnect_mgr.type == CONNECTIONMODE_Hicar && BT_CONNCTION_FLAG &&
           !memcmp(phone_addr_temp1, hicar_remote_addr, sizeof(hicar_remote_addr));
}

static void hicar_fe36_timeout(void *priv)
{
    if ((u32)priv != fe36_generation || !fe36_timer) {
        return;
    }
    fe36_timer = 0;
    if (!hicar_target_active()) {
        stage = HC_IDLE;
        return;
    }
    if (stage == HC_WAIT_HOST_2 || stage == HC_WAIT_PHONE_2) {
        HICAR_LOG("[HiCar] FE35 second reply timeout, fallback to FE36\n");
    } else if (stage != HC_WAIT_FE36) {
        return;
    }

    /* 等待 SDP 结果期间不启动新定时器，避免多个查询同时占用协议栈。 */
    stage = HC_FE36_SDP;
    HICAR_LOG("[HiCar] request FE36 attempt=%u\n", fe36_retries + 1);
    if (RFCOMM_IF_connect(hicar_remote_addr, (u8 *)hicar_fe36_uuid_128, 16)) {
        /* 本地没有提交请求，和远端 SDP 返回失败是两种情况。 */
        stage = HC_IDLE;
        HICAR_LOG("[HiCar] FE36 request rejected locally\n");
    }
}

/* 兜底、第二次回复后的等待、失败重试三者始终只保留一个定时器。 */
static void hicar_schedule_fe36(u32 delay_ms)
{
    hicar_cancel_fe36_timer();
    fe36_timer = sys_timeout_add((void *)fe36_generation, hicar_fe36_timeout, delay_ms);
    if (!fe36_timer) {
        stage = HC_IDLE;
        HICAR_LOG("[HiCar] FE36 timer unavailable\n");
    }
}

void hicar_fe36_sdp_result(u8 failed)
{
    /* 手机提前连上、通道断开或已安排重试时，不再处理重复到达的查询结果。 */
    if (stage != HC_FE36_SDP) {
        return;
    }
    stage = HC_IDLE;
    if (!failed || !hicar_target_active()) {
        /* 查到服务后等待协议栈完成 RFCOMM 建链，不因尚未收到连接事件重复查询。 */
        return;
    }
    if (fe36_retries >= HICAR_FE36_MAX_RETRIES) {
        HICAR_LOG("[HiCar] FE36 SDP retry limit reached\n");
        return;
    }

    ++fe36_retries;
    stage = HC_WAIT_FE36;
    HICAR_LOG("[HiCar] FE36 SDP retry=%u in %u ms\n", fe36_retries, HICAR_FE36_RETRY_MS);
    hicar_schedule_fe36(HICAR_FE36_RETRY_MS);
}

/*
 * from_phone 为 0 表示海奇下发，1 表示手机回复。只观察当前 FE35，不改动报文内容。
 * 日志中第二轮双向报文均以 7F 82 81 开头。按方向和帧头一起判断，避免把首包重发
 * 或分片当成第二次回复。其他版本若没有这个特征，仍由第一次回复启动的定时器兜底。
 */
void hicar_rfcomm_data(u8 local_id, u8 from_phone, const u8 *data, u16 len)
{
    if (local_id != fe35_id || !data || !len) {
        return;
    }
    if (stage == HC_WAIT_HOST) {
        stage = from_phone ? HC_IDLE : HC_WAIT_PHONE;
    } else if (stage == HC_WAIT_PHONE && from_phone) {
        stage = HC_WAIT_HOST_2;
        HICAR_LOG("[HiCar] FE35 first reply, fallback in %u ms\n", HICAR_FE36_GRACE_MS);
        hicar_schedule_fe36(HICAR_FE36_GRACE_MS);
    } else if (len >= 3 && data[0] == 0x7F && data[1] == 0x82 && data[2] == 0x81) {
        if (stage == HC_WAIT_HOST_2 && !from_phone) {
            stage = HC_WAIT_PHONE_2;
            HICAR_LOG("[HiCar] FE35 second request\n");
        } else if (stage == HC_WAIT_PHONE_2 && from_phone) {
            stage = HC_WAIT_FE36;
            HICAR_LOG("[HiCar] FE35 second reply, wait %u ms for FE36\n",
                      HICAR_FE36_AFTER_REPLY_MS);
            hicar_schedule_fe36(HICAR_FE36_AFTER_REPLY_MS);
        }
    }
}
