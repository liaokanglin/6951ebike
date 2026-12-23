/* L&L_AI：串口验帧失败诊断，2026-12-11；HICAR_UART_DIAG_DEBUG 控制新增打印。 */
/* L&L_AI：HiCar 自主回连简化，2026-12-11。 */
#include "btstack/bluetooth.h"
#include "system/includes.h"
#include "asm/uart_dev.h"
#include "system/event.h"
#include "user_cfg.h"
#include "btstack/avctp_user.h"
#include "app_power_manage.h"
#include "app_task.h"
#include "app_main.h"
#include "audio_config.h"
#include "fm_emitter/fm_emitter_manage.h"
#include "asm/fm_inside_api.h"
#include "media/eq_config.h"
#include "media/audio_eq.h"
#include "asm/mcpwm.h"

/* 串口整帧上限与普通命令的栈缓冲区大小不同，HiCar 直接读取事件里的完整帧。 */
#define MAX_FRAME_SIZE 1536
#define UART_CMD_DATA_CAPACITY 1024

/* 手机经 FE35/FE36 发给海奇的 0x0C 上行诊断。1 用短日志替代逐字节打印，
 * 0 恢复原来的十六进制打印。序号和时间只在调试口输出，不写入协议帧。 */
#ifndef HICAR_UART_TX_DIAG
#define HICAR_UART_TX_DIAG 0
#endif
#if HICAR_UART_TX_DIAG
#include "generic/atomic.h"
static volatile u32 uart_tx_irq_count;  /* 仅本串口的发送中断递增，任务只读取。 */
#endif

typedef enum {
    UART_FRAME_INVALID,       /* 帧头或长度错误，测试模式也不能放行 */
    UART_FRAME_BAD_CHECKSUM,  /* 帧头和总长度正确，校验和不匹配 */
    UART_FRAME_VALID
} uart_frame_status_t;
static uart_frame_status_t validate_frame(u8 *frame, u16 length);
int RFCOMM_IF_sendData_New(u8 *pstBtAddr, int sdHandle, char *pbData, u16 wDataLen);

void uart_data_received(u8 *data, u16 data_len);
void gx_uart_get_data(u8 *data, u16 data_len);
void my_cmd_data_send(u8 cmd, u8 *data, u16 data_len);
int bt_modify_name(u8 *new_name);
void bt_hci_event_connection_timeout(struct bt_event * bt);
void gx_update_uart_init();
extern u8 gx_call_phonenumber[20];
extern u8 phone_callback_flag;
extern u8 BT_CONNCTION_FLAG;
extern u8 hfp_ignore_income_connect;
extern void stu_rfcomm_reconn_stop(void);
u8 gx_sco_conn_status = 0;

u8 gx_get_sco_conn_status()
{
    return gx_sco_conn_status;
}

extern u8 gx_get_conn_remote_type();
/*--------------------------------*/
u8 reconnect_flag = 0;
HC_BT_OPEN hc_open_bt = {0};
#if 1
/*
    [[  注意!!!  ]]
    * 如果当系统任务较少时使用本demo，需要将低功耗关闭（#define TCFG_LOWPOWER_LOWPOWER_SEL    0//SLEEP_EN ），否则任务被串口接收函数调用信号量pend时会导致cpu休眠，串口中断和DMA接收将遗漏数据或数据不正确
*/

#define UART_DEV_USAGE_TEST_SEL 2 // uart_dev.c api接口使用方法选择
//  选择1  串口中断回调函数推送事件，由事件响应函数接收串口数据
//  选择2  由task接收串口数据

#define UART_DEV_TEST_MULTI_BYTE 1 // uart_dev.c 读写多个字节api / 读写1个字节api 选择

#define UART_DEV_FLOW_CTRL 0

static u8 uart_cbuf[2048] __attribute__((aligned(4)));
static u8 uart_rxbuf[2048] __attribute__((aligned(4)));

static void my_put_u8hex(u8 dat)
{
    u8 tmp;
    tmp = dat / 16;
    if (tmp < 10)
    {
        putchar(tmp + '0');
    }
    else
    {
        putchar(tmp - 10 + 'A');
    }
    tmp = dat % 16;
    if (tmp < 10)
    {
        putchar(tmp + '0');
    }
    else
    {
        putchar(tmp - 10 + 'A');
    }
    putchar(0x20);
}

// 设备事件响应demo
static void uart_event_handler(struct sys_event *e)
{
    const uart_bus_t *uart_bus;
    u32 uart_rxcnt = 0;

    if ((u32)e->arg == DEVICE_EVENT_FROM_UART_RX_OVERFLOW)
    {
        if (e->u.dev.event == DEVICE_EVENT_CHANGE)
        {
            /* printf("uart event: DEVICE_EVENT_FROM_UART_RX_OVERFLOW\n"); */
            uart_bus = (const uart_bus_t *)e->u.dev.value;
            uart_rxcnt = uart_bus->read(uart_rxbuf, sizeof(uart_rxbuf), 0);
            if (uart_rxcnt)
            {
                printf("get_buffer1:\n");
                for (int i = 0; i < uart_rxcnt; i++)
                {
                    my_put_u8hex(uart_rxbuf[i]);
                    if (i % 16 == 15)
                    {
                        putchar('\n');
                    }
                }
                if (uart_rxcnt % 16)
                {
                    putchar('\n');
                }
#if (!UART_DEV_FLOW_CTRL)
                uart_bus->write(uart_rxbuf, uart_rxcnt);
#endif
            }
            printf("uart out\n");
        }
    }
    if ((u32)e->arg == DEVICE_EVENT_FROM_UART_RX_OUTTIME)
    {
        if (e->u.dev.event == DEVICE_EVENT_CHANGE)
        {
            /* printf("uart event:DEVICE_EVENT_FROM_UART_RX_OUTTIME\n"); */
            uart_bus = (const uart_bus_t *)e->u.dev.value;
            uart_rxcnt = uart_bus->read(uart_rxbuf, sizeof(uart_rxbuf), 0);
            if (uart_rxcnt)
            {
                printf("get_buffer2:\n");
                for (int i = 0; i < uart_rxcnt; i++)
                {
                    my_put_u8hex(uart_rxbuf[i]);
                    if (i % 16 == 15)
                    {
                        putchar('\n');
                    }
                }
                if (uart_rxcnt % 16)
                {
                    putchar('\n');
                }
#if (!UART_DEV_FLOW_CTRL)
                uart_bus->write(uart_rxbuf, uart_rxcnt);
#endif
            }
            printf("uart out\n");
        }
    }
}
SYS_EVENT_HANDLER(SYS_DEVICE_EVENT, uart_event_handler, 0);

static void uart_u_task(void *arg)
{
    const uart_bus_t *uart_bus = arg;
    int ret;
    u32 uart_rxcnt = 0;

    printf("uart_u_task start\n");
    while (1)
    {
#if !UART_DEV_TEST_MULTI_BYTE
        // uart_bus->getbyte()在尚未收到串口数据时会pend信号量，挂起task，直到UART_RX_PND或UART_RX_OT_PND中断发生，post信号量，唤醒task
        ret = uart_bus->getbyte(&uart_rxbuf[0], 0);
        if (ret)
        {
            uart_rxcnt = 1;
            printf("get_byte: %02x\n", uart_rxbuf[0]);
            uart_bus->putbyte(uart_rxbuf[0]);
        }
#else
        // uart_bus->read()在尚未收到串口数据时会pend信号量，挂起task，直到UART_RX_PND或UART_RX_OT_PND中断发生，post信号量，唤醒task
        uart_rxcnt = uart_bus->read(uart_rxbuf, sizeof(uart_rxbuf), 0);
        if (uart_rxcnt)
        {
            printf("get_buffer3:\r\n");
            /* 这里记录本次读到的字节数。uart_data_received() 会将多次读取的数据拼起来验帧。 */
            if (uart_rxcnt >= 512) {
                printf("[HiCar][UART] large RX chunk: %d bytes\n", uart_rxcnt);
            }
            // put_buf(uart_rxbuf, uart_rxcnt);
            uart_data_received(uart_rxbuf, uart_rxcnt);
#if (!UART_DEV_FLOW_CTRL)
            // uart_bus->write(uart_rxbuf, uart_rxcnt);
#endif
        }
#endif
    }
}

static void uart_isr_hook(void *arg, u32 status)
{
    const uart_bus_t *ubus = arg;
    struct sys_event e;

#if HICAR_UART_TX_DIAG
    /* DMA 发送完成中断只计数，不能在中断里打印、等锁或再次发送。 */
    if (status == UT_TX) {
        uart_tx_irq_count++;
        return;
    }
#endif

    // 当CONFIG_UARTx_ENABLE_TX_DMA（x = 0, 1）为1时，不要在中断里面调用ubus->write()，因为中断不能pend信号量
    if (status == UT_RX)
    {
        printf("uart_rx_isr\n");
#if (UART_DEV_USAGE_TEST_SEL == 1)
        e.type = SYS_DEVICE_EVENT;
        e.arg = (void *)DEVICE_EVENT_FROM_UART_RX_OVERFLOW;
        e.u.dev.event = DEVICE_EVENT_CHANGE;
        e.u.dev.value = (int)ubus;
        sys_event_notify(&e);
#endif
    }
    if (status == UT_RX_OT)
    {
        printf("uart_rx_ot_isr\n");
#if (UART_DEV_USAGE_TEST_SEL == 1)
        e.type = SYS_DEVICE_EVENT;
        e.arg = (void *)DEVICE_EVENT_FROM_UART_RX_OUTTIME;
        e.u.dev.event = DEVICE_EVENT_CHANGE;
        e.u.dev.value = (int)ubus;
        sys_event_notify(&e);
#endif
    }
}

static void uart_flow_ctrl_task(void *arg)
{
    const uart_bus_t *uart_bus = arg;
    while (1)
    {
        uart_bus->write("flow control test ", sizeof("flow control test "));
        os_time_dly(100);
    }
}

const uart_bus_t *uart_bus;
static OS_MUTEX uart_mutex;
void uart_queue_init(void);
void uart_dev_test_main()
{
    struct uart_platform_data_t u_arg = {0};
    u_arg.tx_pin = IO_PORTA_05;
    u_arg.rx_pin = IO_PORTA_06;
    u_arg.rx_cbuf = uart_cbuf;
    u_arg.rx_cbuf_size = 2048;
    /* HiCar 认证帧可超过 1024 字节。1536 是驱动的接收中断阈值，
     * 空闲超时也会交付数据，一次 read() 可能只读到半帧。 */
    u_arg.frame_length = 1536;
    printf("[HiCar][UART] RX frame threshold set to %d bytes\n", u_arg.frame_length);
    u_arg.rx_timeout = 5;
    u_arg.isr_cbfun = uart_isr_hook;
    // u_arg.baud = 115200;
    u_arg.baud = 2000000;
    u_arg.is_9bit = 0;
#if UART_DEV_FLOW_CTRL
    u_arg.tx_pin = IO_PORTA_00;
    u_arg.rx_pin = IO_PORTA_01;
    u_arg.baud = 1000000;
    extern void flow_ctl_hw_init(void);
    flow_ctl_hw_init();
#endif
    uart_bus = uart_dev_open(&u_arg);
    if (uart_bus != NULL)
    {
        uart_queue_init();
        os_mutex_create(&uart_mutex);
        printf("uart_dev_open() success\n");
        printf("uart baud :%d\r\n", u_arg.baud);
#if (UART_DEV_USAGE_TEST_SEL == 2)
        os_task_create(uart_u_task, (void *)uart_bus, 6, 1024, 0, "uart_u_task");
#endif
#if UART_DEV_FLOW_CTRL
        os_task_create(uart_flow_ctrl_task, (void *)uart_bus, 31, 128, 0, "flow_ctrl");
#endif
    }
}

void uart_dev_test_del()
{
    os_task_del("uart_u_task");
    os_mutex_del(&uart_mutex, 0);
    uart_dev_close(uart_bus);
    uart_bus = NULL;
    printf("uart_dev_del() success\n");
    // os_time_dly(10);
}

#if UART_DEV_FLOW_CTRL
void uart_change_rts_state(void)
{
    static u8 rts_state = 1;
    extern void change_rts_state(u8 state);
    change_rts_state(rts_state);
    rts_state = !rts_state;
}
#endif

void gx_uart_send_data(u8 *cbuf, uint16_t cbuf_len)
{
    os_mutex_pend(&uart_mutex, 0);
    uart_bus->write(cbuf, cbuf_len);
    os_mutex_post(&uart_mutex);
}

#if HICAR_UART_TX_DIAG
/* 仅用于已组好的 0x0C 数据帧。与 gx_uart_send_data 使用同一把锁和同一次
 * write 调用，在锁内只采样，打印都放到锁外，避免阻塞其他串口命令。 */
static void hicar_uart_trace_send(u8 *frame, u16 frame_len)
{
    static atomic_t tx_seq;
    u32 seq = atomic_inc_return(&tx_seq);
    u32 wait_start, write_start, write_end, irq_before, irq_delta;
    int err;

    /* 帧头 8 字节、通道号 1 字节、末尾小端校验和 2 字节。
     * 例如 666 和 396 字节两片，串口帧长分别为 677 和 407。 */
    u16 sum = frame[frame_len - 2] | ((u16)frame[frame_len - 1] << 8);
    printf("[HiCar][TX] BEGIN seq=%u t=%u ch=0x%02X data=%u frame=%u sum=0x%04X\n",
           seq, sys_timer_get_ms(), frame[8], frame_len - 11, frame_len, sum);

    /* 从打印结束后开始计时，避免把调试口的输出时间算进等锁时间。 */
    wait_start = sys_timer_get_ms();
    err = os_mutex_pend(&uart_mutex, 0);
    if (err) {
        printf("[HiCar][TX] LOCK_ERR seq=%u t=%u err=%d\n", seq, sys_timer_get_ms(), err);
        return;
    }
    /* 持锁取差值，防止下一帧的发送中断被计入本帧。 */
    irq_before = uart_tx_irq_count;
    write_start = sys_timer_get_ms();
    uart_bus->write(frame, frame_len);
    write_end = sys_timer_get_ms();
    irq_delta = uart_tx_irq_count - irq_before;
    os_mutex_post(&uart_mutex);

    /* 时间单位为毫秒。END 只表示本地 write 已返回，irq 是这次写入期间的
     * 发送中断次数。海奇有没有收齐，还要核对对端的 UART 原始接收日志。 */
    printf("[HiCar][TX] END seq=%u start=%u end=%u wait_ms=%u write_ms=%u irq=%u\n",
           seq, write_start, write_end, write_start - wait_start,
           write_end - write_start, irq_delta);
}
#endif
////////////////////////////////////////////////////////////////////////\


int gx_ble_hid_pack_frame(u8 id, u8 *data, u16 data_len, u8 *buffer)
{
    buffer[0] = 0xAC;
    buffer[1] = 0x69;

    u16 pkg_length = 10 + data_len;

    buffer[2] = (u8)(pkg_length & 0xFF); // 低八位;
    buffer[3] = (u8)(pkg_length >> 8);   // 高八位
    buffer[4] = 0x00;
    buffer[5] = id;
    buffer[6] = (u8)(data_len & 0xFF);
    buffer[7] = (u8)(data_len >> 8); // 高八位

    for (int i = 0; i < data_len; i++)
    {
        buffer[8 + i] = data[i];
    }

    u16 checksum = 0;
    for (u16 i = 0; i < pkg_length - 2; ++i)
    { // 不包括校验和部分
        checksum += buffer[i];
        // printf("for times %d-- %x\n", i, checksum);
    }

    buffer[pkg_length - 2] = (u8)(checksum & 0xFF); // 低八位
    buffer[pkg_length - 1] = (u8)(checksum >> 8);   // 高八位

    return pkg_length;
}

void my_cmd_err_send(u8 cmd, u8 data, u16 data_len)
{
    u8 buffer_err[20] = {0};
    int pkg_len_err = gx_ble_hid_pack_frame(cmd, &data, data_len, buffer_err); // 组包
    put_buf(buffer_err, pkg_len_err);
    gx_uart_send_data(buffer_err, pkg_len_err);
}
// 解析状态定义
typedef enum
{
    STATE_WAIT_HEAD1 = 0,    // 等待帧头第一个字节 0xAC
    STATE_WAIT_HEAD2,        // 等待帧头第二个字节 0x69
    STATE_WAIT_LENGTH_LOW,   // 等待长度低字节
    STATE_WAIT_LENGTH_HIGH,  // 等待长度高字节
    STATE_WAIT_RESERVED,     // 等待保留字节
    STATE_WAIT_CMD,          // 等待命令字节
    STATE_WAIT_CMD_LEN_LOW,  // 等待命令长度低字节
    STATE_WAIT_CMD_LEN_HIGH, // 等待命令长度高字节
    STATE_WAIT_DATA,         // 等待数据部分
    STATE_WAIT_CHECKSUM      // 等待校验和
} parse_state_t;

// 全局变量
u8 gx_ble_hid_buf[600];
u16 gx_ble_hid_total_len = 0;
u16 gx_ble_hid_cmd_len = 0;
u16 gx_ble_hid_current_len = 0;
parse_state_t gx_ble_hid_state = STATE_WAIT_HEAD1;
u8 gx_ble_hid_cmd = 0;

u16 gx_uart_check_data_sum(u8 *data, u16 data_len)
{
    u16 tmp_sum = 0;
    for (int i = 0; i < data_len - 2; i++)
    {
        tmp_sum += data[i];
    }

    return tmp_sum;
}


void return_uart_notify(u8 cmd, u16 cmd_len, u8 *data, u16 data_len)
{
    /* memcpy(cur_433_buffer, buffer, size); */
    struct sys_event e;
    e.type = SYS_DEVICE_EVENT;
    e.arg = DEVICE_UART_MASSAGE_NOTIFY;
    e.u.gx_uart.cmd = cmd;
    e.u.gx_uart.cmd_len = cmd_len;

    u8 *data_copy = malloc(data_len);
    if (data_copy)
    {
        memcpy(data_copy, data, data_len);
        e.u.gx_uart.rx_buf = data_copy;
        e.u.gx_uart.rx_buf_len = data_len;
        sys_event_notify(&e);
    }
}

//=======================================pwm配置=========================================//
void my_pwm_init(u32 my_fre, u32 my_pwm_ch, u32 my_time_ch, u32 port_h, u32 port_l)
{
    struct pwm_platform_data pwm_p_data;
    pwm_p_data.pwm_aligned_mode = pwm_edge_aligned; // 边沿对齐
    pwm_p_data.frequency = my_fre;                  // 1KHz

    pwm_p_data.pwm_ch_num = my_pwm_ch;     // pwm_ch1;                        //通道0
    pwm_p_data.pwm_timer_num = my_time_ch; // pwm_timer1;                  //时基选择通道0
    pwm_p_data.duty = 0;                   // 占空比50%
    pwm_p_data.h_pin = port_h;             // IO_PORTB_00;                                  //没有则填 -1。h_pin_output_ch_num无效，可不配置
    pwm_p_data.l_pin = port_l;             // 硬件引脚，l_pin_output_ch_num无效，可不配置
    pwm_p_data.h_pin_output_ch_num = 1;
    pwm_p_data.l_pin_output_ch_num = -1;

    pwm_p_data.complementary_en = 1;       // 两个引脚的波形同步

    mcpwm_init(&pwm_p_data);
}

typedef struct __hc_gpio_set
{
    u32 gpio_pin;
    u8 gpio_pin_mode;
    u8 gpio_pin_old_value;
    u8 gpio_pin_value;
    // u8 gpio_set_ret;
} hc_gpio_set;

// for test
hc_gpio_set gx_hc_gpio[20] =
    {
        0};

void gx_hc_gpio_in_read()
{
    u8 answer_buf[2] = {0};

    for (u8 i = 0; i < 20; i++)
    {
        if (gx_hc_gpio[i].gpio_pin != 0 && gx_hc_gpio[i].gpio_pin_mode == 0)
        {
            gx_hc_gpio[i].gpio_pin_value = gpio_read(gx_hc_gpio[i].gpio_pin);
            if (gx_hc_gpio[i].gpio_pin_old_value != gx_hc_gpio[i].gpio_pin_value)
            {
                printf("index : %d\r\n", i);
                printf("GPIO : %d, GPIO_OLD_VALUE : %d\r\n", gx_hc_gpio[i].gpio_pin, gx_hc_gpio[i].gpio_pin_old_value);
                printf("GPIO : %d, GPIO_VALUE : %d\r\n", gx_hc_gpio[i].gpio_pin, gx_hc_gpio[i].gpio_pin_value);

                answer_buf[0] = gx_hc_gpio[i].gpio_pin;
                answer_buf[1] = gx_hc_gpio[i].gpio_pin_value;
                my_cmd_data_send(GX_SEND_BT_GPI_STAT, answer_buf, 2);
                gx_hc_gpio[i].gpio_pin_old_value = gx_hc_gpio[i].gpio_pin_value;
            }
        }
    }
}
#if 0
void gx_hc_gpio_out_default_init()
{
    for(u8 i = 0; i < 20; i++)
    {
        if(gx_hc_gpio[i].gpio_pin != 0 && gx_hc_gpio[i].gpio_pin_mode == 1)
        {
            gpio_set_die(gx_hc_gpio[i].gpio_pin, 1);  //数字态 IPA2
            gpio_set_direction(gx_hc_gpio[i].gpio_pin, 0); //输出
            gpio_set_pull_down(gx_hc_gpio[i].gpio_pin, 0); //下拉关
            gpio_set_pull_up(gx_hc_gpio[i].gpio_pin, 0); //上拉开
            gpio_direction_output(gx_hc_gpio[i].gpio_pin, gx_hc_gpio[i].gpio_pin_value);//输出高
        }
    }
}
#endif

int gx_hc_gpio_init_check(u32 gpio_pin, u8 pin_mode)  // 检查指定GPIO是否已初始化为指定功能模式
{
    for (u8 i = 0; i < 20; i++)  // 遍历GPIO管理数组，最多支持20个GPIO
    {
        if (gx_hc_gpio[i].gpio_pin == gpio_pin && gx_hc_gpio[i].gpio_pin_mode == pin_mode)  // 判断GPIO引脚编号和功能模式是否同时匹配
        {
            return 0;  // 匹配成功，表示该GPIO已登记为指定功能模式
        }
    }

    return -1;  // 匹配失败，表示该GPIO未登记或功能模式不匹配
}
int gx_set_gpio_function_init(u32 gpio_pin, u8 function)  // 初始化指定GPIO引脚的功能
{
    if (function > 3)  // 判断GPIO功能类型是否超出支持范围
    {
        printf("不支持的function\r\n");
        return -1;     // 功能类型不合法，返回初始化失败
    }

    switch (function)  // 根据功能类型配置GPIO
    {
    case 0: // gpio_in，普通GPIO输入模式
        gpio_set_die(gpio_pin, 1);        // 使能数字输入功能
        gpio_set_direction(gpio_pin, 1);  // 设置GPIO为输入方向
        gpio_set_pull_up(gpio_pin, 0);    // 关闭内部上拉电阻
        gpio_set_pull_down(gpio_pin, 0);  // 关闭内部下拉电阻
        break;

    case 1: // gpio_out，普通GPIO输出模式
        gpio_set_direction(gpio_pin, 0);  // 设置GPIO为输出方向
        gpio_set_pull_up(gpio_pin, 0);    // 关闭内部上拉电阻
        gpio_set_pull_down(gpio_pin, 0);  // 关闭内部下拉电阻
        break;

    case 2: // gpio_pwm，PWM输出模式
        /* code */                       // 预留PWM初始化功能，暂未实现
        break;

    case 3: // gpio_adc，ADC模拟输入模式
        gpio_set_die(gpio_pin, 0);        // 关闭数字输入功能，避免影响模拟信号采集
        gpio_set_direction(gpio_pin, 1);  // 设置GPIO为输入方向
        gpio_set_pull_up(gpio_pin, 0);    // 关闭内部上拉电阻
        gpio_set_pull_down(gpio_pin, 0);  // 关闭内部下拉电阻
        break;

    default:
        break;                           // 默认分支，不执行任何操作
    }

    for (u8 i = 0; i < 20; i++)  // 遍历GPIO管理数组，最多管理20个GPIO
    {
        if (gx_hc_gpio[i].gpio_pin == gpio_pin)  // 判断当前GPIO是否已经登记
        {
            gx_hc_gpio[i].gpio_pin_old_value = 2;      // 将历史电平设置为2，表示初始未知状态
            gx_hc_gpio[i].gpio_pin_mode = function;    // 更新GPIO功能模式
            printf("00 index : %d\r\n", i);            // 打印已登记GPIO的数组下标
            break;                                    // 更新完成，退出循环
        }

        if (gx_hc_gpio[i].gpio_pin == 0)  // 判断当前位置是否为空闲位置
        {
            gx_hc_gpio[i].gpio_pin_old_value = 2;      // 初始化历史电平为未知状态
            gx_hc_gpio[i].gpio_pin_mode = function;    // 保存GPIO功能模式
            gx_hc_gpio[i].gpio_pin = gpio_pin;         // 保存GPIO引脚编号
            printf("11 index : %d\r\n", i);            // 打印新登记GPIO的数组下标
            break;                                    // 登记完成，退出循环
        }
    }

    return 0;  // 返回0，表示函数正常执行结束
}

#if 1
extern int ble_list_smp_pair_set(u8 mode);
extern void user_hid_data_send(u8 report_id, u8 *buff, u16 len);
extern u8 hid_report_map[512];
extern u16 hid_map_len;
int gx_user_set_hid_map(u8 *report_map, u16 report_map_len)
{
    printf("user_write_hid_map \n");
    printf("memcmp(hid_report_map,set_map,map_len) : %d\n", memcmp(hid_report_map, report_map, report_map_len));
    printf("set_map:");
    put_buf(report_map, report_map_len);
    printf("hid_report_map:");
    put_buf(hid_report_map, report_map_len);
    if (memcmp(hid_report_map, report_map, report_map_len) == 0)
    {
        printf("report map is same \n");
        my_cmd_err_send(MY_CMD_OK, 0, 0);
    }
    else
    {
        printf("report map is not same \n");
        memset(hid_report_map, 0, sizeof(hid_report_map));
        memcpy(hid_report_map, report_map, report_map_len);
        // 紧跟在 memset/memcpy 下面同步更新全局长度变量
        hid_map_len = report_map_len;
        int ret = syscfg_write(GX_USER_HID_REPORT_MAP, hid_report_map, report_map_len);
        if (ret < 0) {
            printf("Error: Flash write failed for map data\n");
        }
        syscfg_write(CFG_HQ_HID_MAP_LEN, &report_map_len, sizeof(u16));
        u8 hc_cpureset = 1;
        syscfg_write(CFG_HQ_CPU_RESET_FLAG, &hc_cpureset, sizeof(u8));
        // 4. Disconnect & Reset Procedure
        ble_list_smp_pair_set(4);
        ble_app_disconnect();
        // os_time_dly(10);
        // cpu_reset();
    }
}

static void user_read_hid_map()
{
    int ret = 0;
    syscfg_read(CFG_HQ_HID_MAP_LEN, &hid_map_len, sizeof(u16));
    ret = syscfg_read(GX_USER_HID_REPORT_MAP, hid_report_map, hid_map_len);
    printf("hid_map_len: %d ----- ret : [%d]\n", hid_map_len, ret);

    // u8 hc_cpureset = 0;
    // syscfg_read(CFG_HQ_CPU_RESET_FLAG, &hc_cpureset, sizeof(u8));
}
#endif

void gx_hc_app_init()
{
    // 获取hid 描述符
    user_read_hid_map();

    // gpio_in 扫描开
    sys_timer_add(NULL, gx_hc_gpio_in_read, 100);

    // 上电默认gpio初始化  (暂未启用)
    /* gx_hc_gpio_out_default_init(); */
}

int gx_uart_ble_hid_handle(u8 cmd, u16 cmd_len, u8 *data, u16 data_len)
{
    // printf("ble_data handle");
    u8 cmd_data[256];

    if (cmd == GX_SET_HID_MESSAGE)
    {
        if (cmd_len)
        {
            for (u16 i = 0; i < cmd_len; i++)
            {
                cmd_data[i] = data[8 + i]; // cmd赋值
            }
        }

        printf("cmd b1 send hid data ....\r\n");
        user_hid_data_send(cmd_data[0], cmd_data + 1, cmd_len - 1);
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        return 1;
    }

    return 0;
}
/*
 * 海奇下发 0x0B 的布局为 8 字节帧头 + 1 字节通道号 + 手机数据 + 2 字节校验。
 * 例如 1057 字节帧的数据区为 1047 字节，实际送入 RFCOMM 的数据为 1046 字节。
 * 这里只核对数据区边界，至少需要通道号和 1 字节手机数据。
 * 正常帧按命令字分发。校验失败时命令字可能已损坏，由测试分支单独核对模式和通道。
 */
static bool hicar_uart_payload_valid(const u8 *frame, u16 length)
{
    return frame && length >= 12 && length <= MAX_FRAME_SIZE &&
           (frame[6] | (frame[7] << 8)) == length - 10;
}

static u8 clear_buf[512] = {0};
u8 SET_RFCOMUUID_CONN = 0;
int gx_uart_event_handler(struct notify_uart *nfuart)
{
    printf("start parse\r\n");
    int ret = 0;
    u8 cmd_data_tmp[UART_CMD_DATA_CAPACITY];
    u8 answer_data[128], answer_addr[6];
    u16 answer_len = 0;

    // printf("buf_cnt [%d], cmd_len [%d]\r\n", nfuart->rx_buf_len, nfuart->cmd_len);
    // put_buf(nfuart->rx_buf, nfuart->rx_buf_len);

    if (nfuart->cmd_len) {
        wdt_clear();
        /* 0x0B 不经过 1024 字节的临时数组，避免大帧越界，也不增加任务栈。 */
        if (nfuart->cmd != MY_IAP_GET_DATA_NEW) {
            if (nfuart->cmd_len > sizeof(cmd_data_tmp)) {
                printf("[UART] command too large cmd=0x%02X len=%u\n", nfuart->cmd, nfuart->cmd_len);
                goto release_uart_event;
            }
            memcpy(cmd_data_tmp, nfuart->rx_buf + 8, nfuart->cmd_len);
        }
    }

    switch (nfuart->cmd)
    {
#if 1
    case GX_SET_BT_PIN_FUNCTION:  // 0x30：设置GPIO功能

    printf(">>> --- GX_SET_BT_PIN_FUNCTION --- <<<\n");

    printf("[GPIO INIT] pin=0x%02X, function=%d\r\n",
           cmd_data_tmp[0], cmd_data_tmp[1]);

    ret = gx_set_gpio_function_init(cmd_data_tmp[0],
                                   cmd_data_tmp[1]);  // 初始化GPIO功能

    printf("[GPIO INIT] ret=%d\r\n", ret);

    if(!ret)  // 初始化函数返回成功
    {
        my_cmd_err_send(MY_CMD_OK, 0, 0);  // 发送成功ACK
        printf("[GPIO INIT] SUCCESS\r\n");
    }
    else
    {
        printf("[GPIO INIT] FAIL\r\n");
    }
    break;

    case GX_SET_BT_GPO_POL:  // 0x31：设置GPIO输出电平

        printf(">>> --- GX_SET_BT_GPO_POL --- <<<\n");

        printf("[GPIO WRITE] pin=0x%02X, level=%d\r\n",
            cmd_data_tmp[0], cmd_data_tmp[1]);

        ret = gx_hc_gpio_init_check(cmd_data_tmp[0], 1);  // 检查GPIO是否登记为输出模式

        printf("[GPIO CHECK] ret=%d\r\n", ret);

        if(!ret)
        {
            gpio_write(cmd_data_tmp[0], cmd_data_tmp[1]);  // 设置GPIO输出电平

            printf("[GPIO WRITE] pin=0x%02X, level=%d, read=%d\r\n",
                cmd_data_tmp[0],
                cmd_data_tmp[1],
                gpio_read(cmd_data_tmp[0]));  // 打印GPIO读取值

            my_cmd_err_send(MY_CMD_OK, 0, 0);  // 发送成功ACK，需确认协议是否要求
        }
        else
        {
            printf("[GPIO WRITE] this gpio is not init or init err\r\n");
        }
    break;

    case GX_SET_BT_PWM_PARAM:
        if(cmd_data_tmp[1] == 0x00)
        {
            my_pwm_init(cmd_data_tmp[2]*1000 ,pwm_ch1, pwm_timer1, cmd_data_tmp[0], -1);
        }else if(cmd_data_tmp[1] = 0x01)
        {
            mcpwm_set_duty(pwm_ch1, pwm_timer1, cmd_data_tmp[2]*100); //PB9
        }
    break;

#endif

    case MY_IAP_GET_DATA:
        printf(">>> --- MY_IAP_GET_DATA --- <<<\n");

        RFCOMM_IF_sendData(NULL, 0x0A, cmd_data_tmp, nfuart->cmd_len);
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case MY_SET_BT_NAME:
        printf(">>> --- MY_SET_BT_NAME --- <<<\n");
        u8 my_name[32] = {0};
        ret = memcmp(cmd_data_tmp, get_edr_name(), strlen(get_edr_name()));
        if(ret == 0)
        {
            printf("name is same\r\n");
            my_cmd_err_send(MY_CMD_ERR, 5, 1);
        }else
        {
            memcpy(my_name, cmd_data_tmp, nfuart->cmd_len);

            if(get_total_connect_dev() == 0)
            {
                printf("no remote conn\r\n");
                user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
                user_send_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL);
                user_send_cmd_prepare(USER_CTRL_PAGE_CANCEL, 0, NULL);
                user_send_cmd_prepare(USER_CTRL_CONNECTION_CANCEL, 0, NULL);
            }else
            {
                printf("some remote is conn\r\n");
            }

            printf("name : %s|\r\n", my_name);
            ret = bt_modify_name(my_name);
            if(ret == 1)
            {
                printf("set name success\r\n");
                my_cmd_err_send(MY_CMD_OK, 0, 0);
            }else
            {
                printf("set name err\r\n");
                my_cmd_err_send(MY_CMD_ERR, 5, 1);
            }

            if(hc_open_bt.bt_open == 1)
            {
                // 重新启用扫描和连接功能
                user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_ENABLE, 0, NULL);
                user_send_cmd_prepare(USER_CTRL_WRITE_CONN_ENABLE, 0, NULL);
            }
        }
        break;

    case MY_TURN_ON_BT:
        printf("---------------------------------\r\n");
        printf("---------------------------------\r\n");
        printf("OPEN BT ....\r\n");
        // extern void carplay_bluetooth_init();
        // carplay_bluetooth_init();

        u8 auto_reconn_flag = 0;
        syscfg_read(MY_AUTO_RECONNECT_FLAG, &auto_reconn_flag, 1);
        // clear_current_poweron_memory_search_index(0);

        hc_open_bt.bt_open = 1;
        syscfg_write(CFG_HC_BT_OPEN_STATSUS, &hc_open_bt, sizeof(HC_BT_OPEN));
        if(reconnect_mgr.type != CONNECTIONMODE_Hicar){
             if (auto_reconn_flag == 1)
            {
                reconnect_flag = 1;
                printf("reconn ..... \r\n");
                bt_hci_event_connection_timeout(NULL);
                // bt_wait_connect_and_phone_connect_switch(0);
            }
            else
            {
                bt_hci_event_connection_timeout(NULL);
                // bt_wait_connect_and_phone_connect_switch(0);
            }
        }


        my_cmd_err_send(MY_CMD_OK, 0, 0);
        printf("OPEN BT END ....");
        printf("---------------------------------\r\n");
        printf("---------------------------------\r\n");
        break;
    case MY_IAP_GET_DATA_NEW: {
        /* return_uart_notify() 已按整帧长度复制，事件处理结束才释放这块内存。 */
        u8 *frame = nfuart->rx_buf;
        u16 length = nfuart->rx_buf_len;
        if (!hicar_uart_payload_valid(frame, length) || nfuart->cmd_len != length - 10) {
            printf("[HiCar][UART] invalid event len=%u cmd_len=%u\n", length, nfuart->cmd_len);
            break;
        }
        u8 local_id = frame[8];
        u16 data_len = nfuart->cmd_len - 1;
#if HICAR_UART_CHECKSUM_BYPASS
        /* 事件中的 cmd 指定发送路径，frame[5] 保留收到的原始命令字。
         * 排队期间可能切换模式或断开通道，透传前再确认一次。
         */
        uart_frame_status_t status = validate_frame(frame, length);
        if (status == UART_FRAME_INVALID) {
            break;
        }
        if (status == UART_FRAME_BAD_CHECKSUM && !hicar_rfcomm_is_connected(local_id)) {
            printf("[HiCar][UART][BYPASS] drop offline ch=0x%02X\n", local_id);
            break;
        }
#endif
        /* 从偏移 9 开始发送，不包含通道号和 UART 帧尾。发送接口返回后统一释放事件。 */
        ret = RFCOMM_IF_sendData_New(NULL, local_id, (char *)(frame + 9), data_len);
#if HICAR_UART_CHECKSUM_BYPASS
        if (status == UART_FRAME_BAD_CHECKSUM) {
            printf("[HiCar][UART][BYPASS] send ch=0x%02X len=%u data=%u ret=%d raw_cmd=0x%02X\n",
                   local_id, length, data_len, ret, frame[5]);
        } else
#endif
        if (nfuart->cmd_len > UART_CMD_DATA_CAPACITY || ret) {
            /* 仅记录大包和接口异常。ret 是本地发送结果，手机是否接受还要看下一条应答。 */
            printf("[HiCar][UART] send ch=0x%02X len=%u data=%u ret=%d\n",
                   local_id, length, data_len, ret);
        }
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
    }

    /* 关蓝牙前先撤销 FE35 延时启动和 FE36 补连，避免关机过程中又发起连接。 */
    case MY_TURN_OFF_BT:
        if (reconnect_mgr.type == CONNECTIONMODE_Hicar) {
            hicar_reconnect_stop();
        }
        printf("close bt .......\r\n");

        user_send_cmd_prepare(USER_CTRL_DISCONNECTION_HCI, 0, NULL); // 断开当前所有蓝牙连接

        user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL); // 关闭蓝牙可发现
        user_send_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL); // 关闭蓝牙可连接

        hc_open_bt.bt_open = 0;
        syscfg_write(CFG_HC_BT_OPEN_STATSUS, &hc_open_bt, sizeof(HC_BT_OPEN));

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
#if 1
    case MY_SET_BT_MODE:
        printf("set bt mode %d, \r\n", cmd_data_tmp[0]);
        switch (cmd_data_tmp[0])
        {
        case 0:
            /* code */ // 空闲.....
            app_task_switch_to(APP_IDLE_TASK);
            my_cmd_err_send(MY_CMD_OK, 0, 0);
            break;

        case 1:
            /* code */ // iis....
            app_task_switch_to(APP_LINEIN_TASK);
            my_cmd_err_send(MY_CMD_OK, 0, 0);
            break;

        case 2:
            /* code */ // bt ....
            app_task_switch_to(APP_BT_TASK);
            my_cmd_err_send(MY_CMD_OK, 0, 0);
            break;

        case 3:
            /* code */ // fmrx ....
            app_task_switch_to(APP_FM_TASK);
            my_cmd_err_send(MY_CMD_OK, 0, 0);
            break;

        default:
            my_cmd_err_send(MY_CMD_ERR, 0x01, 1);
            break;
        }

        break;
#endif

    case MY_SET_BT_RESET:
        cpu_reset();
        break;

    case MY_BT_SET_PIN_PAIR:
        // int RFCOMM_IF_disconnect(u8 *pstBtAddr, int pHandle);
        // RFCOMM_IF_disconnect(0,0);

        u8 pair_flag_tmp = 0;
        ret = syscfg_read(CFG_HC_PAIR_PIN_CODE, &pair_flag_tmp, 1);
        printf("MY_BT_SET_PIN_PAIR : will_set[%d], state_now[%d]\r\n", cmd_data_tmp[0], pair_flag_tmp);
        if(cmd_data_tmp[0] == pair_flag_tmp)
        {
            // 已经设置成功
            printf("is same\r\n");
            my_cmd_err_send(MY_CMD_OK, 0, 0);
        }else{
            pair_flag_tmp = cmd_data_tmp[0];
            syscfg_write(CFG_HC_PAIR_PIN_CODE, &pair_flag_tmp, 1);
            my_cmd_err_send(MY_CMD_OK, 0, 0);

            os_time_dly(10);
            cpu_reset();
        }

        break;

    case GX_BT_SET_RFCOMUUID_CONN:
        extern u8 switch_ble_mac_hicar;
        printf("GX_BT_SET_RFCOMUUID_CONN %d\r\n", cmd_data_tmp[0]);
        printf("switch_ble_mac_hicar : %d\r\n", switch_ble_mac_hicar);
        printf("SET_RFCOMUUID_CONN : %d\r\n", SET_RFCOMUUID_CONN);
        if(cmd_data_tmp[0] == SET_RFCOMUUID_CONN){//如果设置的值和当前值相同，则不需要重新设置
            printf("SET_RFCOMUUID_CONN is same\r\n");
            break;
        }
        /* 仍可读取旧模式时清理 HiCar 任务，避免定时器在新模式下操作旧通道。 */
        if (reconnect_mgr.type == CONNECTIONMODE_Hicar) {
            hicar_reconnect_stop();
        }
        reconnect_mgr.type = cmd_data_tmp[0];
        if(reconnect_mgr.type == CONNECTIONMODE_Hicar)
        {
            printf("hicar mode init\r\n");
            // hfp_ignore_income_connect = 1;
            extern void  switch_to_hicar_mode(void);
            switch_to_hicar_mode();//ble地址和bt地址相同
            hicar_mode_init();
        }else{//(reconnect_mgr.type不为CONNECTIONMODE_Hicar
            // hfp_ignore_income_connect = 0;
            extern void carplay_bluetooth_init();
            carplay_bluetooth_init();
        }
        if(switch_ble_mac_hicar == 1 && reconnect_mgr.type != CONNECTIONMODE_Hicar)
        {
            printf("switch_ble_mac_hicar\r\n");
            switch_to_carplay_mode();//ble地址和bt地址不同
        }
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_UART_UPDATE:
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        uart_dev_test_del();
        gx_update_uart_init();

        printf("uart update init end\r\n");
        break;
#if 1
    case GX_SET_BLE_ADV_DATA:
        //设置ble广播数据
        printf("cmd af set ble adv data ....\r\n");
        // <adv/rsp>  <data>
        int custom_ble_adv_data_set(BLE_ADV_TYPE adv_type, u8 *data, u8 len);
        custom_ble_adv_data_set(cmd_data_tmp[0], cmd_data_tmp + 1, nfuart->cmd_len - 1);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    /*HID 部分 ------- ↓ */
    case GX_SET_HID_DESCRIPTOR:
    printf("cmd b0 set hid report map ....\r\n");
    // if (app_get_curr_task() != APP_BT_TASK)
    // {
    //     printf("Not in BT task, switching to BT...\r\n");
    //     // 主动请求切回蓝牙模式（根据你 SDK 的 API 调用，如 app_task_switch_to(APP_BT_TASK)）
    //     // app_task_switch_to(APP_BT_TASK);

    //     // 如果支持缓存或延迟处理，可在此缓存 HID map，待切入 BT TASK 完毕后再执行 gx_user_set_hid_map
    //     // 或者给上位机回复忙/稍后再试
    //     my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
    //     break;
    // }
    gx_user_set_hid_map(cmd_data_tmp, nfuart->cmd_len);
    break;

        // case GX_SET_HID_MESSAGE:
        //     printf("cmd b1 send hid data ....\r\n");
        //     // if(app_get_curr_task() != APP_BT_TASK)
        //     // {
        //     //     printf("TASK ERR\r\n");
        //     //     my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
        //     //     break;
        //     // }
        //     user_hid_data_send(cmd_data_tmp[0], cmd_data_tmp+1, nfuart->cmd_len - 1);

        //     my_cmd_err_send(MY_CMD_OK, 0, 0);
        // break;

    case GX_SET_HID_DEVICE_NAME:
        printf("cmd b2 set hid ble name ....\r\n"); // 打印日志：收到设置 HID 蓝牙名称的指令
        {
            int changed = ble_set_local_name(cmd_data_tmp, nfuart->cmd_len);
            if (changed < 0) {
                my_cmd_err_send(MY_CMD_ERR, 0x05, 1);
                break;
            }
            if (changed) {
                extern void gx_ble_name_set(void);
                gx_ble_name_set();
            }
            my_cmd_err_send(MY_CMD_OK, 0, 0);
        }
        break;

    case GX_GET_HID_DEVICE_NAME:
        printf("cmd b3 get hid ble name ....\r\n");
        const char *hc_ble_name = ble_get_local_name();
        my_cmd_data_send(GX_SEND_HID_DEVICE_NAME, (u8 *)hc_ble_name, strlen(hc_ble_name));
        my_cmd_err_send(MY_CMD_OK, 0, 0);

        break;
    case GX_SET_HID_RADIO_FREQ_START:
        printf("cmd b5 open hid ble power ....\r\n");
        ble_module_enable(1);

        hc_open_bt.ble_open = 1;
        syscfg_write(CFG_HC_BT_OPEN_STATSUS, &hc_open_bt, sizeof(HC_BT_OPEN));
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
    case GX_SET_HID_RADIO_FREQ_STOP:
        printf("cmd b6 close hid ble power ....\r\n");
        ble_module_enable(0);

        hc_open_bt.ble_open = 0;
        syscfg_write(CFG_HC_BT_OPEN_STATSUS, &hc_open_bt, sizeof(HC_BT_OPEN));
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
    case GX_GET_HID_DEVICE_STATUS:
        printf("cmd b7 get hid ble conn_status....\r\n");
        if (bt_ble_is_connected())
        {
            answer_data[0] = 0x01;
        }
        else
        {
            answer_data[0] = 0x00;
        }
        answer_len += 1;
        my_cmd_data_send(GX_SEND_HID_STATUS, answer_data, answer_len);
        break;
    case GX_GET_HID_FW_VERSION:
        printf("cmd b9 get hid fw version ....\r\n"); // 蓝牙固件版本

        break;
    case GX_SET_HID_FACTORY_SETTINGS:
        printf("cmd bb set ble factory reset....\r\n"); // 恢复出厂

        break;
    case GX_SET_HID_DELETE_DEVICE:
        printf("cmd bc set unpair ....\r\n"); // 取消配对
        ble_list_smp_pair_set(4);
        ble_app_disconnect();

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
    case GX_GET_HID_BATTERY_LEVEL:
        printf("cmd bd set hid report map ....\r\n");
        printf("get_vbat_percent: %d\n", get_vbat_percent());
        answer_data[0] = get_vbat_percent();
        answer_len += 1;
        my_cmd_data_send(GX_SEND_HID_BATTERY_LEVEL, answer_data, answer_len);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_HID_DEVICE_DISCONNECT:
        printf("cmd bf set disconn hid ble....\r\n");
        ble_app_disconnect();

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
#endif
    case MY_GET_BT_NAME:
        printf(">>> --- MY_GET_BT_NAME --- <<<\n");
        char *my_bt_name = get_edr_name();
        printf("name :%s ---- \n", my_bt_name);
        my_cmd_data_send(MY_SEND_BT_NAME, my_bt_name, strlen(my_bt_name));
        my_cmd_err_send(MY_CMD_OK, 0, 0);

        break;

    case MY_GET_PHONE_NAME:
        printf(">>> --- MY_GET_PHONE_NAME --- <<<\n");
        char *my_phone_name = my_get_phone_name();

        printf("name :%s ---- \n", my_phone_name);

        my_cmd_data_send(MY_SEND_PHONE_NAME, my_phone_name, strlen(my_phone_name));
        my_cmd_err_send(MY_CMD_OK, 0, 0);

        break;

    case MY_GET_BT_MAC:
        printf(">>> --- MY_GET_BT_MAC --- <<<\n");
        memcpy(answer_addr, bt_get_mac_addr(), 6); // 拷贝地址
        printf("answer_addr :\n");
        put_buf(answer_addr, 6);
        my_cmd_data_send(MY_SEND_BT_MAC, answer_addr, 6);
        my_cmd_err_send(MY_CMD_OK, 0, 0);

        break;

    case MY_GET_PHONE_MAC:
        printf(">>> --- MY_GET_PHONE_MAC --- <<<\n");

        memcpy(answer_addr, my_get_phone_addr(), 6); // 拷贝地址
        printf("answer_addr :\n");
        put_buf(answer_addr, 6);

        my_cmd_data_send(MY_SEND_PHONE_MAC, answer_addr, 6);
        my_cmd_err_send(MY_CMD_OK, 0, 0);

        break;

    case MY_DISCONNECT_PHONE:
        printf(">>> --- MY_DISCONNECT_PHONE --- <<<\n");
        /* 收到 0xCC 时，HiCar 分支只停止回连任务。通道是否已断开需看 RFCOMM 断开事件。 */
        if (reconnect_mgr.type == CONNECTIONMODE_Hicar) {
            hicar_reconnect_stop();
            // hfp_ignore_income_connect = 1;
            // bt_hci_event_connection_timeout(NULL);
            // user_send_cmd_prepare(USER_CTRL_DISCONNECTION_HCI, 0, NULL);
            break;
        }
        user_send_cmd_prepare(USER_CTRL_DISCONNECTION_HCI, 0, NULL);
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
    case MY_RECONNECT_PHONE:
        printf(">>> --- MY_RECONNECT_PHONE --- <<<\n");
        u8 recon_mac[6] = {0};
        reconnect_flag = 1;
        syscfg_read(MY_RECONNECT_MAC, recon_mac, 6);
        printf("phone_addr : \n");
        put_buf(recon_mac, 6);
        user_send_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, recon_mac); // test

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case MY_DELETE_PHONE:
        printf(">>> --- MY_DELETE_PHONE --- <<<\n");
        user_send_cmd_prepare(USER_CTRL_DISCONNECTION_HCI, 0, NULL);
        user_send_cmd_prepare(USER_CTRL_DEL_ALL_REMOTE_INFO, 0, NULL);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case MY_GET_BT_STATE:
        printf(">>> --- MY_GET_BT_STATE --- <<<\n");
        if (BT_CONNCTION_FLAG == 1)
        {
            my_cmd_err_send(MY_BT_STATE, 2, 1);
        }
        else
        {
            my_cmd_err_send(MY_BT_STATE, 3, 1);
        }
        break;

    case MY_ASK_VERSION:
        printf(">>> --- MY_ASK_VERSION --- <<<\n");
        // u8 my_version[30] = "CarPlay695-V1-20260416";
        // my_cmd_data_send(MY_ANSWER_VERSION, my_version, strlen(my_version));
        extern u8 version_data[32];
        my_cmd_data_send(MY_ANSWER_VERSION, version_data, strlen(version_data));

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case MY_SET_VOL:
        printf("MY_SET_VOL\r\n");
        if (cmd_data_tmp[0] < 0)
        {
            my_cmd_err_send(MY_CMD_ERR, 5, 1);
        }
        else
        {
            printf("vol_set %d", cmd_data_tmp[0]);
            app_audio_set_volume(APP_AUDIO_STATE_MUSIC, cmd_data_tmp[0], 1);
            user_send_cmd_prepare(USER_CTRL_HFP_CALL_SET_VOLUME, 1, &cmd_data_tmp[0]);

            my_cmd_err_send(MY_CMD_OK, 0, 0);
        }

        break;

    case MY_GET_VOL:
        printf("MY_GET_VOL\r\n");
        printf("2222222222222:%d\n", app_audio_get_volume(APP_AUDIO_STATE_MUSIC));
        answer_data[0] = app_audio_get_volume(APP_AUDIO_STATE_MUSIC);
        my_cmd_data_send(MY_SEND_VOL, answer_data, 1);
        break;

    case MY_CARPLAY_RECONN:
        printf("--MY_CARPLAY_RECONN--\r\n");
        /* 海奇在 HiCar 模式请求回连时，记录指令来源供蓝牙连接成功后使用。 */
        reconnect_flag = reconnect_mgr.type == CONNECTIONMODE_Hicar ? MY_CARPLAY_RECONN : 1;
        bt_hci_event_connection_timeout(NULL);
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_GET_BT_PBAP: // 获取电话本

        printf("--GX_GET_BT_PBAP--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        user_send_cmd_prepare(USER_CTRL_PBAP_READ_ALL, 0, NULL);
        phone_callback_flag = GX_GET_BT_PBAP;
        break;

    case GX_GET_BT_PBAP_PART: // 通话记录

        printf("--GX_GET_BT_PBAP_PART--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        user_send_cmd_prepare(USER_CTRL_PBAP_READ_PART, 0, NULL);
        phone_callback_flag = GX_GET_BT_PBAP_PART;
        break;

    case GX_GET_BT_CALL_STATUS: // 当前通话状态

        printf("--GX_GET_BT_CALL_STATUS--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        answer_data[0] = 0;
        switch (get_call_status())
        {
        case BT_CALL_INCOMING:
        case BT_CALL_OUTGOING:
        case BT_CALL_ACTIVE:
            /* code */
            answer_data[1] = get_call_status();
            break;

        case BT_CALL_HANGUP:
            /* code */
            answer_data[1] = 1;
            break;

        default:
            break;
        }
        answer_len += 2;
        my_cmd_data_send(GX_SEND_BT_CALL_STATUS, answer_data, answer_len);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_CALL_BACK:

        printf("--GX_SET_BT_CALL_BACK--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }

        printf("phone_len : %d", nfuart->cmd_len);
        put_buf(cmd_data_tmp, nfuart->cmd_len);
        user_send_cmd_prepare(USER_CTRL_DIAL_NUMBER, nfuart->cmd_len, cmd_data_tmp);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_DTMF_SEND:

        printf("--GX_SET_BT_DTMF_SEND--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }

        printf("phone_len : %d", nfuart->cmd_len);
        put_buf(cmd_data_tmp, nfuart->cmd_len);
        user_send_cmd_prepare(USER_CTRL_HFP_DTMF_TONES, nfuart->cmd_len, cmd_data_tmp);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_CALL_STATUS:

        printf("--GX_SET_BT_CALL_STATUS--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }

        if (cmd_data_tmp[0] == 1)
        {
            user_send_cmd_prepare(USER_CTRL_HFP_CALL_ANSWER, 0, NULL);
        }
        else if (cmd_data_tmp[0] == 2)
        {
            user_send_cmd_prepare(USER_CTRL_HFP_CALL_HANGUP, 0, NULL);
        }

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_GET_BT_CALLING_PHONE_NUMBER:

        printf("--GX_GET_BT_CALLING_PHONE_NUMBER--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }

        my_cmd_data_send(GX_SEND_BT_CALLING_PHONE_NUMBER, gx_call_phonenumber + 1, gx_call_phonenumber[0]);
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_MUSIC_TRACK_DETAILS:

        printf("--GX_SET_BT_MUSIC_TRACK_DETAILS--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        // 打开蓝牙歌词信息获取
        extern u8 uart_get_bt_music_info_flag;
        uart_get_bt_music_info_flag = cmd_data_tmp[0];

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_GET_PHONE_TIME:
        printf("--GX_GET_PHONE_TIME--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }

        extern u8 time_get_active_reporting;
        time_get_active_reporting = 0;
        if (gx_get_conn_remote_type() == 1)
        {
            user_send_cmd_prepare(USER_CTRL_MAP_READ_TIME, 0, NULL);
        }
        else
        {
            user_send_cmd_prepare(USER_CTRL_HFP_GET_PHONE_DATE_TIME, 0, NULL);
        }

        // my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_GET_A2DP_PLAYING_STATUS:
        printf("--GX_GET_A2DP_PLAYING_STATUS--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        answer_data[0] = 0;
        answer_data[1] = get_bt_connect_status();
        my_cmd_data_send(GX_SEND_A2DP_PLAYING_STATUS, answer_data, 2);
        // if(answer_data[1] == BT_STATUS_PLAYING_MUSIC)
        // {
        //     // music playing
        // }else
        // {
        //     // music display
        // }
        break;

    case GX_GET_BT_MUSIC_PLAYING_TIME:
        printf("--GX_GET_BT_MUSIC_PLAYING_TIME--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        user_send_cmd_prepare(USER_CTRL_AVCTP_OPID_GET_PLAY_TIME, 0, NULL);
        break;

    case GX_SET_BT_CALLING_SCO_STATUS:
        printf("--GX_SET_BT_CALLING_SCO_STATUS--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            printf("app_get_curr_task() : %d\r\n", app_get_curr_task());
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        user_send_cmd_prepare(USER_CTRL_SCO_LINK, 0, NULL);
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_HFP_ENABLE:
        // printf("--GX_SET_BT_HFP_ENABLE--\r\n");
        // printf("(get_curr_channel_state() & HFP_CH): %d\r\n", (get_curr_channel_state() & HFP_CH));
        // if (cmd_data_tmp[0] == 0) {
        //     printf("Disabling HFP...\r\n");
        //     user_send_cmd_prepare(USER_CTRL_HFP_DISCONNECT, 0, NULL);
        //     hfp_ignore_income_connect = 1;
        // } else {
        //     // if (!(get_curr_channel_state() & HFP_CH)) {
        //     printf("Enabling HFP...\r\n");
        //     user_send_cmd_prepare(USER_CTRL_HFP_CMD_BEGIN, 0, NULL);
        //     hfp_ignore_income_connect = 0;
        //         // bt_hci_event_connection_timeout(NULL);
        //     // }
        // }
        // my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_GET_BT_CALLING_SCO_STATUS:
        printf("--GX_GET_BT_CALLING_SCO_STATUS--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        answer_data[0] = 1;
        answer_data[1] = gx_get_sco_conn_status();
        my_cmd_data_send(GX_SEND_BT_CALLING_SCO_STATUS, answer_data, 2);

        break;
    case GX_SET_BT_CONN_PINCODE:
        printf("--GX_SET_BT_CONN_PINCODE--\r\n");
        if (nfuart->cmd_len != 4)
        {
            printf("SET PIN CODE ERR len is not 4\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x05, 1);
            break;
        }
        void gx_set_pin_code(char *pin_code);
        gx_set_pin_code(cmd_data_tmp);
        break;

    case GX_SET_HICAR_RECONNECT: {
        printf("--GX_SET_HICAR_RECONNECT--\r\n");
#if HICAR_HOST_CHANNEL_CONTROL
        /* 数据区只接受一个二进制字节。先检查长度，旧版空帧不能读取 cmd_data_tmp[0]。 */
        if (nfuart->cmd_len != 1 || cmd_data_tmp[0] > 1) {
            printf("[HiCar][FA] invalid parameter, expected one byte 00 or 01\n");
            my_cmd_err_send(MY_CMD_ERR, 0x04, 1);  // 命令格式错误
            break;
        }
        if (reconnect_mgr.type != CONNECTIONMODE_Hicar) {
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);  // 当前蓝牙模式不支持 HiCar
            break;
        }
        if (hicar_host_channel_connect(cmd_data_tmp[0])) {
            my_cmd_err_send(MY_CMD_ERR, 0x05, 1);  // 经典蓝牙未连接或本地无法发起查询
            break;
        }
#else
        /* 兼容旧版海奇，收到空参数 0xFA 后由蓝牙端控制双通道回连。 */
        extern u8 phone_addr_temp1[6];
        hicar_reconnect_start(phone_addr_temp1);
#endif
        /* OK 仅表示本地受理。实际连接成功由 RFCOMM 回调通过 0x0A 上报。 */
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
    }

    case GX_GET_BT_CONN_PINCODE:
        printf("--GX_GET_BT_CONN_PINCODE--\r\n");
        const char *bt_get_pin_code();
        memcpy(answer_data, bt_get_pin_code(), 4);
        put_buf(answer_data, 4);

        my_cmd_data_send(GX_SEND_BT_CONN_PINCODE, answer_data, 4);

        break;

    case GX_SET_BT_MUSIC_STATUS:
        printf("--GX_SET_BT_MUSIC_STATUS--\r\n");
        if (app_get_curr_task() != APP_BT_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        if (cmd_data_tmp[0] == 1)
        {
            // 上一曲
            bt_key_music_prev();
        }
        else if (cmd_data_tmp[0] == 2)
        {
            // 下一曲
            bt_key_music_next();
        }
        else if (cmd_data_tmp[0] == 3)
        {
            // 播放
            // check a2dp is active.....
            bt_key_music_pp();
        }
        else if (cmd_data_tmp[0] == 4)
        {
            // 暂停
            // check a2dp is active.....
            bt_key_music_pp();
        }
        else if (cmd_data_tmp[0] == 5)
        {
            // 音量增
            void bt_key_vol_up();
            bt_key_vol_up();
        }
        else if (cmd_data_tmp[0] == 6)
        {
            // 音量减
            void bt_key_vol_down();
            bt_key_vol_down();
        }
        else
        {
            my_cmd_err_send(MY_CMD_ERR, 0x05, 1);
        }

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
#if TCFG_APP_FM_EMITTER_EN
    case GX_SET_FMTX_ON_OFF:

        printf("--GX_SET_FMTX_ON_OFF--\r\n");
        printf("FM tx fre ... %d", fm_emitter_manage_get_fre());
        if(!cmd_data_tmp[0])
        {
            fm_emitter_manage_stop();
            printf("FM tx stop ...\r\n");
        }else
        {
            fm_emitter_manage_start();
            printf("FM tx start ...\r\n");
        }
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_FMTX_POWER:

        printf("--GX_SET_FMTX_POWER--\r\n");

        fm_emitter_manage_set_power(cmd_data_tmp[0], fm_emitter_manage_get_fre());

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_FMTX_FREQUENCY:

        printf("--GX_SET_BT_FMTX_FREQUENCY--\r\n");
        u16 fmtx_fre = ( (u16)cmd_data_tmp[0] ) | ( (u16)cmd_data_tmp[1] << 8 );

        fm_emitter_manage_set_fre(fmtx_fre);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;
#endif
    case GX_SET_FMRX_ON_OFF: // 播放 暂停
        if (app_get_curr_task() != APP_FM_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }

        void gx_fm_volume_pp(u8 enable); //
        printf("--GX_SET_FMRX_ON_OFF--\r\n");
        if (app_get_curr_task() != APP_FM_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x01, 1);
            break;
        }

        // gx_fm_volume_pp(cmd_data_tmp[0]);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_FMRX_AUTO_SEARCH: //

        printf("--GX_SET_FMRX_AUTO_SEARCH--\r\n");
        if (app_get_curr_task() != APP_FM_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_FMRX_SEARCH_RANGE:

        printf("--GX_SET_FMRX_SEARCH_RANGE--\r\n");
        if (app_get_curr_task() != APP_FM_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }

        // fm_scan_all();
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_FMRX_DAC_OUTPUT_LR:
        printf("--GX_SET_BT_FMRX_DAC_OUTPUT_LR--\r\n");

        printf("app_get_curr_task:%d\n", app_get_curr_task());
        if (app_get_curr_task() != APP_FM_TASK)
        {
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        if (cmd_data_tmp[0] == 0)
        {
            fm_inside_set_stereo(0); // fm 单声道
        }
        else if (cmd_data_tmp[0] == 1)
        {
            fm_inside_set_stereo(1); // fm 双声道
        }

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_FMRX_Search_Power:
        printf("--GX_SET_BT_FMRX_Search_Power--\r\n");
        if (app_get_curr_task() != APP_FM_TASK)
        {
            printf("TASK ERR\r\n");
            my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
            break;
        }
        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    case GX_SET_BT_FMRX_DAC_EQ_MODE:
        printf("--GX_SET_BT_DAC_EQ_MODE--\r\n");
        // if (app_get_curr_task() != APP_FM_TASK && app_get_curr_task() != APP_BT_TASK)
        // {
        //     printf("TASK ERR\r\n");
        //     my_cmd_err_send(MY_CMD_ERR, 0x06, 1);
        //     break;
        // }
        int eq_mode_set(EQ_MODE mode);
        if(cmd_data_tmp[0] == 6)
        {
            extern struct eq_seg_info eq_tab_custom[];
            for(int i = 0; i < 10; i++)
            {
                s8 eq_gain = (s8)cmd_data_tmp[i+1];

                if (eq_gain < -12 || eq_gain > 12) {
                    // 可以打印日志或直接限制
                    eq_gain = (eq_gain < -12) ? -12 : 12;
                }
                printf("set gain : i:[%d] gain:[%d]\r\n", i, eq_gain);
                eq_tab_custom[i].gain = eq_gain;
                // eq_tab_custom[i].gain = (s8)cmd_data_tmp[i+1];
            }
        }

        eq_mode_set(cmd_data_tmp[0]);

        my_cmd_err_send(MY_CMD_OK, 0, 0);
        break;

    default:
        // 不支持的命令
        printf("CMD unrecognized or CMD Untreated\r\n");
        my_cmd_err_send(MY_CMD_ERR, 0x02, 1);
        break;
    }

release_uart_event:
    if (nfuart->rx_buf)
    {
        free(nfuart->rx_buf);
        nfuart->rx_buf = NULL; // 避免悬空指针
    }

    mem_stats();
}

#if 1

/*****************************
 * 简化的队列帧解析器
 *****************************/

/* L&L_AI：串口异常诊断开关；只增加观测，不改变验帧或丢弃策略。 */
#ifndef HICAR_UART_DIAG_DEBUG
#define HICAR_UART_DIAG_DEBUG 1
#endif
#if HICAR_UART_DIAG_DEBUG
#define UART_DIAG(...) printf(__VA_ARGS__)
#else
#define UART_DIAG(...) ((void)0)
#endif
/* 每次上电最多详细打印 8 次异常，防止打印拖慢收数放大故障。 */
static u32 uart_diag_fail_count;
static u32 uart_diag_overflow_bytes;
static u32 uart_diag_resync_bytes;
static u16 uart_diag_last_rx_len;
#define QUEUE_SIZE 2048

static u8 g_rx_queue[QUEUE_SIZE];
static u16 g_queue_head = 0;
static u16 g_queue_tail = 0;
static u16 g_queue_count = 0;

static u8 g_frame_buffer[MAX_FRAME_SIZE];
static u16 g_frame_len = 0;
static u16 g_frame_expected = 0;
static bool g_in_frame = false;

// 初始化
void uart_queue_init(void)
{
    uart_diag_fail_count = 0;
    uart_diag_overflow_bytes = 0;
    uart_diag_resync_bytes = 0;
    uart_diag_last_rx_len = 0;
    g_queue_head = 0;
    g_queue_tail = 0;
    g_queue_count = 0;
    g_frame_len = 0;
    g_frame_expected = 0;
    g_in_frame = false;
    printf("UART queue initialized\n");
#if HICAR_UART_TX_DIAG
    printf("[HiCar][TX] 0x0C trace enabled, time unit=ms\n");
#endif
#if HICAR_UART_CHECKSUM_BYPASS
    printf("[HiCar][UART][BYPASS] TEST enabled, HiCar FE35/FE36 ignore bad checksum and raw cmd\n");
#endif
}

// 队列操作
static void queue_push(u8 data)
{
    if (g_queue_count >= QUEUE_SIZE)
    {
        uart_diag_overflow_bytes++;
        // 队列满，丢弃最早的数据
        g_queue_head = (g_queue_head + 1) % QUEUE_SIZE;
        g_queue_count--;
    }

    g_rx_queue[g_queue_tail] = data;
    g_queue_tail = (g_queue_tail + 1) % QUEUE_SIZE;
    g_queue_count++;
}

static bool queue_pop(u8 *data)
{
    if (g_queue_count == 0)
    {
        return false;
    }

    *data = g_rx_queue[g_queue_head];
    g_queue_head = (g_queue_head + 1) % QUEUE_SIZE;
    g_queue_count--;

    return true;
}

static bool queue_peek(u16 offset, u8 *data)
{
    if (offset >= g_queue_count)
    {
        return false;
    }

    u16 index = (g_queue_head + offset) % QUEUE_SIZE;
    *data = g_rx_queue[index];
    return true;
}

static u16 queue_size(void)
{
    return g_queue_count;
}

static void queue_remove(u16 count)
{
    if (count > g_queue_count)
    {
        count = g_queue_count;
    }

    g_queue_head = (g_queue_head + count) % QUEUE_SIZE;
    g_queue_count -= count;
}

/*
 * 海奇串口帧按字节排列，多字节字段低位在前。
 * AC 69 | 总长 2 字节 | 帧编号 1 字节（本工程组帧时填 0）| 命令 1 字节 | 数据长度 2 字节 | 数据 | 校验和 2 字节
 * 总长包含 8 字节头和 2 字节校验和。计算时从 AC 开始累加，跳过末尾校验和，只保留低 16 位。
 * 例如总长 737 时应累加前 735 字节，数据区长 727 字节，包含 HiCar 的本地通道号。
 */
static u16 calculate_checksum(u8 *data, u16 length)
{
    u16 sum = 0;
    for (u16 i = 0; i < length - 2; i++)
    {
        sum += data[i];
    }
    return sum;
}

/*
 * BAD 日志中 calc 是本地累加值，recv 是帧尾携带的值，delta 是两者相减后保留的低 16 位。
 * 例如 0xBDBD - 0xBDF0 得到 -51，打印为 0xFFCD。差值无法定位错误字节。
 * queue 表示当前队列字节数，last_rx 是最近一次读取的字节数。
 * overflow_bytes 只统计本解析队列满时挤掉的字节，
 * resync_bytes 只统计寻找帧头时跳过的非帧头字节，两者都是初始化以来的累计值。
 * 大帧只打印头 32 和尾 16 字节，避免在收包任务里长时间打印。
 */
static void uart_diag_bad_frame(u8 *frame, u16 length, u16 qsize)
{
    uart_diag_fail_count++;
#if HICAR_UART_DIAG_DEBUG
    u16 sum;
    u16 received;
    u16 declared;
    u16 payload;
    u16 i;
    u8 a, b;
    if (uart_diag_fail_count > 8 || length < 8) {
        return;
    }
    sum = calculate_checksum(frame, length);
    received = frame[length - 2] | (frame[length - 1] << 8);
    declared = frame[2] | (frame[3] << 8);
    payload = frame[6] | (frame[7] << 8);
    UART_DIAG("[HiCar][UART][BAD] t=%u n=%u cmd=0x%02X len=%u declared=%u payload=%u expected=%d queue=%u last_rx=%u\n",
              sys_timer_get_ms(), uart_diag_fail_count, frame[5], length, declared,
              payload, (int)length - 10, qsize, uart_diag_last_rx_len);
    UART_DIAG("[HiCar][UART][BAD] calc=0x%04X recv=0x%04X delta=0x%04X overflow_bytes=%u resync_bytes=%u head=%u tail=%u\n",
              sum, received, (u16)(sum - received), uart_diag_overflow_bytes,
              uart_diag_resync_bytes, g_queue_head, g_queue_tail);
    UART_DIAG("[HiCar][UART][BAD] first bytes:\n");
    put_buf(frame, length < 32 ? length : 32);
    if (length > 32) {
        UART_DIAG("[HiCar][UART][BAD] last 16 bytes:\n");
        put_buf(frame + length - 16, 16);
    }
    /* 查找队列中的下一个帧头位置，辅助判断丢字节或帧边界错位。 */
    for (i = 1; i + 1 < qsize; i++) {
        if (queue_peek(i, &a) && queue_peek(i + 1, &b) && a == 0xAC && b == 0x69) {
            UART_DIAG("[HiCar][UART][BAD] next AC69 offset=%u (candidate only)\n", i);
            break;
        }
    }
    if (i + 1 >= qsize) {
        UART_DIAG("[HiCar][UART][BAD] no next AC69 in queue\n");
    }
    if (uart_diag_fail_count == 8) {
        UART_DIAG("[HiCar][UART][BAD] detail limit reached\n");
    }
#endif
}

/* 帧头 8 字节、帧尾 2 字节。区分结构错误和校验和错误，防止误放行残帧。 */
static uart_frame_status_t validate_frame(u8 *frame, u16 length)
{
    if (length < 10 || length > MAX_FRAME_SIZE ||
        frame[0] != 0xAC || frame[1] != 0x69 ||
        (frame[2] | (frame[3] << 8)) != length) {
        return UART_FRAME_INVALID;
    }

    u16 calculated_sum = calculate_checksum(frame, length);
    /* 低字节在前，例如帧尾 F0 BD 表示 0xBDF0。 */
    u16 received_sum = frame[length - 2] | (frame[length - 1] << 8);
    return calculated_sum == received_sum ? UART_FRAME_VALID : UART_FRAME_BAD_CHECKSUM;
}

#if HICAR_UART_CHECKSUM_BYPASS
/*
 * 仅在帧头及总长度正确、校验和错误时调用。即使 frame[5] 从 0x0B 变成 0x00，
 * 也按数据区首字节选择通道。hicar_rfcomm_is_connected() 同时检查 HiCar 模式、
 * 蓝牙连接及 FE35/FE36 的实际连接记录。不猜测通道，不改写手机数据。
 */
static bool hicar_uart_allow_bad_checksum(u8 *frame, u16 length)
{
    if (!hicar_uart_payload_valid(frame, length)) {
        return false;
    }
    if (!hicar_rfcomm_is_connected(frame[8])) {
        printf("[HiCar][UART][BYPASS] reject inactive ch=0x%02X\n", frame[8]);
        return false;
    }

    /* 只检查疑似 JSON 的内容。FE35 也会传二进制，不能用字符串函数查找 0x00。
     * 偏移从 0 开始，帧偏移 9 即手机数据的第 0 字节。仅提示，不修改原始数据。
     */
    printf("[HiCar][UART][BYPASS] accept ch=0x%02X len=%u raw_cmd=0x%02X calc=0x%04X recv=0x%04X\n",
           frame[8], length, frame[5], calculate_checksum(frame, length),
           frame[length - 2] | (frame[length - 1] << 8));
    if (frame[9] == '{' || frame[length - 3] == '}') {
        for (u16 i = 9; i < length - 2; i++) {
            if (frame[i] < 0x20 || frame[i] > 0x7E) {
                printf("[HiCar][UART][BYPASS] nonprint frame_off=%u data_off=%u byte=0x%02X\n",
                       i, i - 9, frame[i]);
                break;
            }
        }
    }
    return true;
}
#endif

// 处理帧
static void process_frame(u8 *frame, u16 length)
{
    printf("Processing frame, length: %d\n", length);
    put_buf(frame, length);

    u8 cmd = frame[5], ret = 0;
    u16 cmd_len = frame[6] | (frame[7] << 8);
    printf("Command: 0x%02X, Cmd length: %d\n", cmd, cmd_len);

    if (cmd_len != length - 10)
    {
        printf("cmd len or framelen err");
        return;
    }

    /* 0x0B 按完整 UART 帧检查长度，不能套用普通命令的临时数组大小。 */
    if (cmd == MY_IAP_GET_DATA_NEW && !hicar_uart_payload_valid(frame, length)) {
        printf("[HiCar][UART] invalid data length=%u\n", cmd_len);
        return;
    }
    ret = gx_uart_ble_hid_handle(cmd, cmd_len, frame, length);
    if (!ret)
    {
        return_uart_notify(cmd, cmd_len, frame, length);
    }
}

// 从队列中查找和处理帧
static void process_queue(void)
{
    // 简单算法：每次只处理队列头部的数据

    while (1)
    {
        u16 qsize = queue_size();

        // 如果没有足够的数据，退出
        if (qsize < 8)
        {
            break;
        }

        // 查看队列头部的数据
        u8 head_data[8];
        bool have_head = true;
        for (int i = 0; i < 8; i++)
        {
            if (!queue_peek(i, &head_data[i]))
            {
                have_head = false;
                break;
            }
        }

        if (!have_head)
        {
            break;
        }

        // 检查是否是有效的帧头
        if (head_data[0] == 0xAC && head_data[1] == 0x69)
        {
            // 读取长度字段
            u16 frame_len = head_data[2] | (head_data[3] << 8);

            // 验证长度
            if (frame_len < 8 || frame_len > MAX_FRAME_SIZE)
            {
                // 长度无效，丢弃第一个字节，继续
                printf("Invalid frame length %d, discarding 1 byte\n", frame_len);
                queue_remove(1);
                continue;
            }

            // 检查是否有完整帧
            if (qsize >= frame_len)
            {
                // 提取完整帧
                static u8 frame[MAX_FRAME_SIZE];
                for (u16 i = 0; i < frame_len; i++)
                {
                    queue_peek(i, &frame[i]);
                }

                uart_frame_status_t status = validate_frame(frame, frame_len);
                if (status == UART_FRAME_VALID) {
                    /* 校验正确的帧继续按原命令处理，包括 0x00 应答和其他控制指令。 */
                    process_frame(frame, frame_len);
                } else {
                    uart_diag_bad_frame(frame, frame_len, qsize);
#if HICAR_UART_CHECKSUM_BYPASS
                    if (status == UART_FRAME_BAD_CHECKSUM &&
                        hicar_uart_allow_bad_checksum(frame, frame_len)) {
                        /*
                         * 只把事件类型指定为 HiCar 数据，串口原帧保持不变。
                         * 跳过通用命令分发，防止损坏的命令字触发关机、断连或 HID 操作。
                         * return_uart_notify() 会复制整帧，事件处理时只发送 frame[9] 到帧尾校验之前。
                         */
                        return_uart_notify(MY_IAP_GET_DATA_NEW, frame_len - 10, frame, frame_len);
                        queue_remove(frame_len);
                        continue;
                    }
#endif
                    /* 无法确定数据边界或通道时，逐字节寻找下一帧。 */
                    printf("Frame validation failed, discarding 1 byte\n");
                    queue_remove(1);
                    continue;
                }
                queue_remove(frame_len);
                continue;
            }
            else
            {
                /* 例如队列已有 112 字节、声明总长 737，就保留这 112 字节，等后续数据再验帧。 */
                if (frame_len >= 512) {
                    printf("[HiCar][UART] wait complete frame: have=%d expect=%d\n",
                           qsize, frame_len);
                }
                break;
            }
        }
        else
        {
            // 不是帧头，丢弃第一个字节
            uart_diag_resync_bytes++;
            queue_remove(1);
        }
    }
}

// 接收数据入口
void uart_data_received(u8 *data, u16 data_len)
{
    /* 仅记录接收块长度；溢出按字节累计，在失败诊断中统一输出。 */
    uart_diag_last_rx_len = data_len;
    // 将数据推入队列
    for (u16 i = 0; i < data_len; i++)
    {
        queue_push(data[i]);
    }

    // 处理队列中的数据
    process_queue();
}

// 兼容原有的gx_uart_get_data接口
void gx_uart_get_data(u8 *data, u16 data_len)
{
    uart_data_received(data, data_len);
}

// 重置解析器
void uart_parser_reset(void)
{
    uart_queue_init();
    printf("UART parser reset\n");
}

// 获取队列状态（用于调试）
void uart_queue_status(void)
{
    printf("Queue: size=%d\n", queue_size());
}

#endif

void my_cmd_data_send(u8 cmd, u8 *data, u16 data_len)
{
    u8 buffer_return[1024] = {0};

    int pkg_len_return = gx_ble_hid_pack_frame(cmd, data, data_len, buffer_return); // 组包

#if HICAR_UART_TX_DIAG
    /* 0x0C 的数据区至少含一个本地通道号。保留每个 RFCOMM 分片原样发送，
     * 不拼包、不重发，避免改变海奇端的认证数据和分片边界。 */
    if (cmd == MY_IAP_SEND_DATA_NEW && data_len >= 1) {
        hicar_uart_trace_send(buffer_return, pkg_len_return);
        return;
    }
#endif
    put_buf(buffer_return, pkg_len_return);

    gx_uart_send_data(buffer_return, pkg_len_return);
}


void gx_update_uart_init()
{
    #include "uart_update.h"
    // uart_update_cfg  update_cfg = {
    //     .rx = IO_PORTA_06,
    //     .tx = IO_PORTA_05,
    //     .output_channel = CH1_UT1_TX,
    //     .input_channel = INPUT_CH0
    // };
    // uart_update_init(&update_cfg);

    // uart_dev_close(uart_bus);
    //os_task_del("uart_u_task");
    // os_time_dly(10);
    uart_update_cfg  update_cfg = {
        .rx = IO_PORTA_06,
        .tx = IO_PORTA_05,
        .output_channel = CH1_UT1_TX,
        .input_channel = INPUT_CH0
    };
    uart_update_init(&update_cfg);
}
#endif