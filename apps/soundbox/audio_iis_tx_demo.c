#include "media/includes.h"
#include "app_config.h"
#include "audio_config.h"
#include "asm/includes.h"
#include "audio_link.h"
#include "media/audio_splicing.h"
#include "aec_user.h"

#include "effect_parm.h"
#include "clock_cfg.h"
#include "media/audio_drc.h"
#include "media/effects_adj.h"
#include "audio_effect/audio_eff_default_parm.h"
#if TCFG_IIS_ENABLE
extern struct audio_adc_hdl adc_hdl;
extern ALINK_PARM alink0_param;

#define ADC_TEST_CH_NUM         1   /* ADC通道数量，一般为1或2（max = 2） */
#define ADC_TEST_BUF_NUM        2   /* ADC采样缓冲buf数量 */
//#define ADC_TEST_IRQ_POINTS     256 /* ADC采样中断点数，与IIS中断点数成整数倍 */
#define ADC_TEST_IRQ_POINTS     256 /* ADC采样中断点数，与IIS中断点数成整数倍 */
#define ADC_TEST_BUFS_SIZE      (ADC_TEST_CH_NUM * ADC_TEST_BUF_NUM * ADC_TEST_IRQ_POINTS) /* ADC总采样缓冲大小（采样点数） */

#define IIS_AEC_FRAME_POINTS    320 /* AEC 输出为 16 kHz 单声道，每帧 20 ms（640 B） */
#define IIS_SRC_FRAME_POINTS    (IIS_AEC_FRAME_POINTS * 3) /* 16 kHz → 48 kHz */
/* cbuf_write 需要整帧空间，额外预留一个 ADC 中断周期（16 ms）的待发送数据。 */
#define ADC_2_IIS_TX_CBUF_LEN   ((IIS_SRC_FRAME_POINTS + ADC_TEST_IRQ_POINTS * 3) * 2 * sizeof(s16))

struct adc_2_iis_tx_hdl {
    struct audio_adc_output_hdl adc_output; /* ADC输出回调句柄 */
    struct adc_mic_ch mic_ch;               /* MIC通道句柄 */
    s16 adc_buf[ADC_TEST_BUFS_SIZE];        /* ADC原始采样数据缓冲区 */
    s16 dual_data[IIS_SRC_FRAME_POINTS * 2] __attribute__((aligned(4))); /* 先存重采样单声道，再原地扩展为双声道 */
    cbuffer_t cbuf;                         /* 发送给IIS的环形缓冲区控制结构体 */
    u8 *buf;                                /* 环形缓冲区底层内存指针 */
};
static struct adc_2_iis_tx_hdl *adc_2_iis_tx = NULL; /* 全局采集转IIS发送句柄 */

#include "Resample_api.h"
static RS_STUCT_API *sw_src_api = NULL;     /* 软件重采样算法接口指针 */
static u8 *sw_src_buf = NULL;               /* 软件重采样内部工作内存 */

static u32 sw_src_need_buf;                 /* 软件重采样所需内存字节数 */

/* 初始化软件重采样模块：in_sr为输入采样率，out_sr为输出采样率 */
int my_sw_src_init(u32 in_sr, u32 out_sr)
{
    sw_src_api = get_rs16_context();        /* 获取16位PCM重采样上下文接口 */
    g_printf("sw_src_api:0x%x\n", sw_src_api);
    ASSERT(sw_src_api);

    sw_src_need_buf = sw_src_api->need_buf(); /* 查询重采样所需的内存大小 */
    g_printf("sw_src_buf:%d\n", sw_src_need_buf);

    sw_src_buf = zalloc(sw_src_need_buf);   /* 分配并清零重采样工作内存 */
    ASSERT(sw_src_buf);

    RS_PARA_STRUCT rs_para_obj;
    rs_para_obj.nch = 1;                    /* 设置重采样通道数为单声道 */
    rs_para_obj.new_insample = in_sr;       /* 设置输入采样率 */
    rs_para_obj.new_outsample = out_sr;     /* 设置输出采样率 */
    printf("sw src,in = %d,out = %d\n", rs_para_obj.new_insample, rs_para_obj.new_outsample);

    sw_src_api->open(sw_src_buf, &rs_para_obj); /* 打开并配置重采样实例 */
    return 0;
}

extern int mic_to_iis(s16 *data, int len);
int my_newsrI = 16000;                      /* 目标/参考采样率变量 */
int my_iis_cbuf = 0;                        /* 记录当前IIS环形缓冲区数据长度 */
extern u32 my_get_iis_cbuf();

/* AEC处理后的音频输出回调：负责重采样并送入IIS发送缓冲（data为PCM指针，len为字节数） */
int my_usb_mic_aec_output(s16 *data, u16 len)
{
    int outlen = len;
    s16 *outdat = data;

    if (!adc_2_iis_tx) {
        return len;
    }

    if (sw_src_api && sw_src_buf) {
        /* 重采样接口没有输出容量参数，调用前先检查 AEC 帧长。 */
        if (len > IIS_AEC_FRAME_POINTS * sizeof(s16)) {
            printf("IIS: oversized AEC frame, %u bytes\n", len);
            return len;
        }
        my_iis_cbuf = my_get_iis_cbuf();    /* 获取当前IIS环形缓冲区已缓存字节数 */
        // wdt_clear();
        // printf(">>> : %d ,%d, %d\n",my_newsrI, cbuf_get_data_len(&adc_2_iis_tx->cbuf), my_iis_cbuf);

        /* 执行重采样：输入采样点数为 len >> 1（s16占2字节），返回输出采样点数 */
        outdat = adc_2_iis_tx->dual_data;
        outlen = sw_src_api->run(sw_src_buf, data, len >> 1, outdat);
        /* 预留另一半空间用于双声道扩展。 */
        if (outlen <= 0 || outlen > IIS_SRC_FRAME_POINTS) {
            if (outlen != 0) {
                printf("IIS: invalid SRC output, %d points\n", outlen);
            }
            return len;
        }
        outlen = outlen << 1;               /* 采样点数转换为字节数 */
    }

    mic_to_iis(outdat, outlen);
    return len;
}

/* ADC中断输出回调函数：将采集到的原始MIC PCM送入AEC算法输入端 */
static void adc_output_handle(void *priv, s16 *data, int len)
{
    audio_aec_inbuf(data, len);
}

/* 获取当前IIS环形缓冲区中可读数据的字节数 */
u32 my_get_iis_cbuf()
{
    u32 my_iis_cbuf_len = 0;
    my_iis_cbuf_len = cbuf_get_data_len(&adc_2_iis_tx->cbuf);
    return my_iis_cbuf_len;
}

/* 将单声道PCM转为双声道并写入IIS发送环形缓冲区（len为字节数） */
int mic_to_iis(s16 *data, int len)
{
    if (!adc_2_iis_tx || !data || len <= 0 || (len & 1) ||
        len > sizeof(adc_2_iis_tx->dual_data) / 2) {
        return 0;
    }
    /* 重采样时 data 与 dual 指向同一块内存，从后向前写，避免覆盖未读采样。 */
    s16 *dual = adc_2_iis_tx->dual_data;
    for (int i = (len >> 1) - 1; i >= 0; --i) {
        s16 sample = data[i];
        dual[2 * i] = sample;
        dual[2 * i + 1] = sample;
    }
    len <<= 1;                              /* 双声道数据字节数翻倍 */
    int wlen = cbuf_write(&adc_2_iis_tx->cbuf, adc_2_iis_tx->dual_data, len); /* 写入IIS发送cbuf */
    if (wlen != len) {
        static u8 short_writes;
        if (short_writes++ == 0) {          /* 首次及之后每 256 次短写提示一次 */
            printf("IIS: cbuf short write %d/%d, queued=%d\n", wlen, len, my_iis_cbuf);
        }
    }

    // mic_drc_open_test();

    return len;
}

extern u8 open_mic_flag;

/* IIS TX中断回调函数：从环形缓冲区读取音频数据发送给IIS外设 */
static void iis_output_handle(u8 ch, s16 *buf, u16 len)
{
    int rlen = cbuf_read(&adc_2_iis_tx->cbuf, buf, len); /* 从cbuf读取指定长度字节送入IIS DMA/buf */

    if (rlen != len) {
        // putchar('b');                    /* 读取不足（缓冲区欠载/数据不够提示） */
    }
}

/* 初始化ADC采集、AEC以及IIS TX发送模块 */
int adc_2_iis_tx_demo_open(u16 sr)
{
    if (adc_2_iis_tx) {
        return -1;                          /* 已初始化则直接返回失败 */
    }
    adc_2_iis_tx = zalloc(sizeof(struct adc_2_iis_tx_hdl)); /* 分配模块主句柄内存 */
    if (!adc_2_iis_tx) {
        printf("adc_2_iis_tx zalloc err\n");
        return -1;
    }

    /* 分配并初始化IIS发送环形缓冲区 */
    adc_2_iis_tx->buf = zalloc(ADC_2_IIS_TX_CBUF_LEN);
    cbuf_init(&adc_2_iis_tx->cbuf, adc_2_iis_tx->buf, ADC_2_IIS_TX_CBUF_LEN);

    // void my_drc_creat();
    // my_drc_creat();

    /* 配置并打开ADC MIC通道 */
    int ret = 0;
    ret = audio_adc_mic_open(&adc_2_iis_tx->mic_ch, AUDIO_ADC_MIC_CH, &adc_hdl); /* 打开MIC通道 */
    ret = audio_adc_mic_set_gain(&adc_2_iis_tx->mic_ch, audio_aec_iis_mic_gain());
    audio_mic_0dB_en(0);                    /* 使能MIC 0dB直通/增益档位控制 */
    ret = audio_adc_mic_set_sample_rate(&adc_2_iis_tx->mic_ch, 16000); /* 设置MIC采样率为16kHz */
    ret = audio_adc_mic_set_buffs(&adc_2_iis_tx->mic_ch, adc_2_iis_tx->adc_buf, ADC_TEST_IRQ_POINTS * 2, ADC_TEST_BUF_NUM); /* 设置ADC采样缓冲 */

    /* 注册ADC数据输出回调并启动AEC测试初始化 */
    adc_2_iis_tx->adc_output.handler = adc_output_handle;
    audio_adc_add_output_handler(&adc_hdl, &adc_2_iis_tx->adc_output); /* 挂载ADC输出处理回调 */
    extern void aec_test();
    aec_test();                             /* 初始化AEC算法及重采样 */

    /* 初始化ALINK/IIS发送通道 */
    alink_init(&alink0_param);              /* 初始化ALINK硬件参数 */
    alink_channel_init(ALINK1_PORTA, TCFG_IIS_OUTPUT_DATAPORT_SEL, ALINK_DIR_TX, iis_output_handle); /* 初始化IIS TX通道及回调 */

    return 0;
}

/* 启动MIC采集与IIS发送 */
int adc_2_iis_tx_demo_start()
{
    audio_adc_mic_start(&adc_2_iis_tx->mic_ch); /* 启动ADC MIC采集 */
    // printf("%d", adc_2_iis_tx->mic_ch);
    alink_start(ALINK1_PORTA);              /* 启动ALINK1_PORTA发送 */
}

/* 关闭并释放ADC、AEC、重采样及IIS相关资源 */
int adc_2_iis_tx_demo_close(void)
{
    if (!adc_2_iis_tx) {
        return -1;                          /* 未初始化或已经关闭 */
    }

    // 1. 移除ADC回调函数
    if (&adc_2_iis_tx->adc_output) {
        audio_adc_del_output_handler(&adc_hdl, &adc_2_iis_tx->adc_output);
    }

    // 2. 关闭ADC MIC通道
    if (&adc_2_iis_tx->mic_ch) {
        audio_adc_mic_close(&adc_2_iis_tx->mic_ch);
    }

    // 3. 关闭IIS发送通道（根据实际SDK封装选择对应关闭接口）
    // 若系统有alink_channel_close接口可在此调用
    alink_uninit(&alink0_param);            /* 反初始化ALINK0参数 */
    // alink_channel_close(ALINK1_PORTA, TCFG_IIS_OUTPUT_DATAPORT_SEL, ALINK_DIR_TX);

    // 若仅需停止发送可使用停止接口
    // alink_stop(ALINK1_PORTA, ALINK_DIR_TX);

    // 若有独立IIS关闭接口可在此调用
    // iis_output_close();

    // 4. 关闭AEC模块
    audio_aec_close();

    /* 释放软件重采样内存并清空指针 */
    if (sw_src_buf) {
        free(sw_src_buf);
        sw_src_buf = NULL;
        sw_src_api = NULL;
    }

    // 5. 若有DRC模块，在此处关闭并释放

    // 6. 释放环形缓冲区底层内存
    if (adc_2_iis_tx->buf) {
        free(adc_2_iis_tx->buf);
        adc_2_iis_tx->buf = NULL;
    }

    // 7. 清空cbuf状态
    cbuf_clear(&adc_2_iis_tx->cbuf);

    // 8. 释放主结构体并置空指针
    free(adc_2_iis_tx);
    adc_2_iis_tx = NULL;

    printf("adc_2_iis_tx closed\n");
    return 0;
}
#endif

extern int my_sw_src_init(u32 in_sr, u32 out_sr);
extern int mic_to_iis(s16 *data, int len);
extern int my_usb_mic_aec_output(s16 *data, u16 len);

/* AEC算法处理后的输出回调：转发给重采样与IIS发送流程 */
static int my_aec_output_hdl(s16 *data, u16 len)
{
    my_usb_mic_aec_output(data, len);
    return len;
}

/* 初始化AEC（16kHz采样率）并将输出重采样至48kHz */
void aec_test()
{
    // audio_aec_open(16000, 0xff, my_aec_output_hdl); // AEC_MODE_REDUCE：打开AEC算法模块
    audio_aec_set_dly_est(1);   /* iis demo 场景开延时估计 */
    audio_aec_open(16000, -1, my_aec_output_hdl); /* 打开16kHz AEC模块，绑定输出回调 */
    my_sw_src_init(16000, 48000);           /* 初始化16kHz转48kHz重采样，适配IIS输出 */
}

u8 my_mic_gain = 0;                         /* 当前MIC增益值记录 */

/* 动态设置MIC增益 */
void my_set_mic_gain(u8 gain)
{
    my_mic_gain = gain;
    audio_adc_mic_set_gain(&adc_2_iis_tx->mic_ch, gain); /* 更新MIC硬件增益 */
}








