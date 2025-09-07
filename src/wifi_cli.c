#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(wifi_ctrl, CONFIG_LOG_DEFAULT_LEVEL);

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>
#include <zephyr/net/dhcpv4_server.h>

/* ==== Zephyr 兼容：STA 枚举其实叫 WIFI_MODE_INFRA ==== */
#ifndef WIFI_MODE_STA
#define WIFI_MODE_STA WIFI_MODE_INFRA
#endif

/* ==== 官方入口：无条件声明，避免切模式时隐式声明告警 ==== */
extern int wifi_softap_mode_ready(void);
extern int wifi_station_mode_ready(void);

/* ---------------- 模式选择：AP / STA ----------------
 * 默认 AP 固定模式。改为 STA：把宏值改为 1
 */
#ifndef WIFI_CLI_FIXED_MODE_STA
#define WIFI_CLI_FIXED_MODE_STA  0    /* 0=AP, 1=STA */
#endif

#define WIFI_CLI_MODE_AP   0
#define WIFI_CLI_MODE_STA  1

#if WIFI_CLI_FIXED_MODE_STA
  #define WIFI_CLI_FIXED_MODE  WIFI_CLI_MODE_STA
#else
  #define WIFI_CLI_FIXED_MODE  WIFI_CLI_MODE_AP
#endif

/* 便捷：拿到第一个 Wi-Fi 接口 */
static inline struct net_if *wifi_iface(void)
{
    return net_if_get_first_wifi();
}

/* ---------------- 控制线程与命令 ---------------- */
enum wifi_cmd_type {
    WIFI_CMD_UP = 1,
    WIFI_CMD_SHUTDOWN = 2,
};
struct wifi_cmd {
    enum wifi_cmd_type type;
};
K_MSGQ_DEFINE(wifi_cmd_q, sizeof(struct wifi_cmd), 8, 4);   /* 深度 8，4 字节对齐 */

/* 冷却窗口：刚关机后延迟再起，避免残留事件与资源撞车 */
static int64_t last_shutdown_ms;
#define WIFI_RESTART_COOLDOWN_MS 300

/* 独立控制线程（避免阻塞系统 workqueue） */
#define WIFI_CTRL_STACK_SIZE  (8 * 1024)   /* STA/SoftAP 里 wpa_supp 回调较深，6KB 更稳 */
#define WIFI_CTRL_PRIO        10
static K_THREAD_STACK_DEFINE(wifi_ctrl_stack, WIFI_CTRL_STACK_SIZE);
static struct k_thread wifi_ctrl_thread;

/* 运行状态机（通用） */
enum wifi_run_state {
    WIFI_STATE_OFF = 0,
    WIFI_STATE_STARTING,
    WIFI_STATE_RUNNING,
};
static atomic_t g_state = ATOMIC_INIT(WIFI_STATE_OFF);

/* 小工具：状态读写 */
static inline enum wifi_run_state wifi_get_state(void)
{
    return (enum wifi_run_state)atomic_get(&g_state);
}
static inline void wifi_set_state(enum wifi_run_state s)
{
    atomic_set(&g_state, s);
}

/* ---- 关机路径（幂等 + 深清理） ---- */
static void wifi_do_shutdown(void)
{
    struct net_if *iface = wifi_iface();
    if (!iface) {
        LOG_ERR("No Wi-Fi interface found.");
        return;
    }

    /* 1) AP 禁用（若当前是 AP；不是则返回 -ENOTSUP / -EINVAL，忽略即可） */
    (void)net_mgmt(NET_REQUEST_WIFI_AP_DISABLE, iface, NULL, 0);

    /* 2) 停 DHCPv4 Server（官方样例 up 时先启 DHCP，关机务必停） */
    net_dhcpv4_server_stop(iface);   /* 幂等，已停则无事 */

    /* 3) STA 断开（仅当 iface_mode 为 STA/INFRA 时才断开，避免 “not in STA mode” 噪声） */
    struct wifi_iface_status st = {0};
    if (net_mgmt(NET_REQUEST_WIFI_IFACE_STATUS, iface, &st, sizeof(st)) == 0) {
        if (st.iface_mode == WIFI_MODE_STA) {
            (void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
        }
    }

    /* 4) 给事件线程一个收尾窗口，避免残留事件撞上下一次 up */
    k_sleep(K_MSEC(150));

    /* 5) 最后再 down 接口（幂等） */
    if (net_if_is_admin_up(iface)) {
        int ret = net_if_down(iface);
        if (ret) {
            LOG_ERR("net_if_down() failed (%d)", ret);
        } else {
            LOG_INF("Wi-Fi down.");
        }
    } else {
        LOG_INF("Wi-Fi already down.");
    }

    wifi_set_state(WIFI_STATE_OFF);
    last_shutdown_ms = k_uptime_get();
}

/* ---- AP 上电路径（阻塞在专用控制线程中） ---- */
static int __unused wifi_do_up_ap(void)
{
    struct net_if *iface = wifi_iface();
    if (!iface) {
        LOG_ERR("No Wi-Fi interface found.");
        return -ENODEV;
    }

    enum wifi_run_state st = wifi_get_state();
    if (st == WIFI_STATE_STARTING || st == WIFI_STATE_RUNNING) {
        LOG_WRN("AP is already %s",
                st == WIFI_STATE_RUNNING ? "RUNNING" : "STARTING");
        return 0;
    }

    /* 防御：接口 up（幂等） */
    if (!net_if_is_admin_up(iface)) {
        int ret = net_if_up(iface);
        if (ret) {
            LOG_ERR("net_if_up() failed (%d)", ret);
            return ret;
        }
        LOG_INF("Interface up.");
    }

    wifi_set_state(WIFI_STATE_STARTING);
    LOG_INF("Fixed mode = AP, run SoftAP flow...");

    /* 官方 softap 入口（可能阻塞，在线程中安全） */
    int r = wifi_softap_mode_ready();
    if (r) {
        LOG_ERR("SoftAP flow failed (%d)", r);
        wifi_do_shutdown();
        return r;
    }

    wifi_set_state(WIFI_STATE_RUNNING);
    return 0;
}

/* ---- STA 上电路径（阻塞在专用控制线程中） ---- */
static int __unused wifi_do_up_sta(void)
{
    struct net_if *iface = wifi_iface();
    if (!iface) {
        LOG_ERR("No Wi-Fi interface found.");
        return -ENODEV;
    }

    enum wifi_run_state st = wifi_get_state();
    if (st == WIFI_STATE_STARTING || st == WIFI_STATE_RUNNING) {
        LOG_WRN("STA is already %s",
                st == WIFI_STATE_RUNNING ? "RUNNING" : "STARTING");
        return 0;
    }

    /* 防御：接口 up（幂等） */
    if (!net_if_is_admin_up(iface)) {
        int ret = net_if_up(iface);
        if (ret) {
            LOG_ERR("net_if_up() failed (%d)", ret);
            return ret;
        }
        LOG_INF("Interface up.");
    }

    /* 清理可能的残留连接（幂等） */
    (void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);

    wifi_set_state(WIFI_STATE_STARTING);
    LOG_INF("Fixed mode = STA, run Station flow...");

    /* 官方 station 入口（可能阻塞，在线程里执行是安全的） */
    int r = wifi_station_mode_ready();
    if (r) {
        LOG_ERR("Station flow failed (%d)", r);
        wifi_do_shutdown();
        return r;
    }

    wifi_set_state(WIFI_STATE_RUNNING);
    return 0;
}

/* ---- 统一的 up 调度 ---- */
static void wifi_do_up(void)
{
#if (WIFI_CLI_FIXED_MODE == WIFI_CLI_MODE_AP)
    (void)wifi_do_up_ap();
#else
    (void)wifi_do_up_sta();
#endif
}

/* ---- 控制线程主体（合并命令 + 冷却窗口 + AP 预清理） ---- */
static void wifi_ctrl_thread_fn(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);

    struct wifi_cmd cmd, last;

    /* 可选：观察当前线程栈余量
    size_t unused = 0;
    (void)k_thread_stack_space_get(k_current_get(), &unused);
    LOG_INF("wifi_ctrl stack unused at start: %u bytes", (unsigned)unused);
    */

    while (1) {
        /* 先取一条 */
        k_msgq_get(&wifi_cmd_q, &cmd, K_FOREVER);

        /* 把队列里剩下的全拿出来，只执行最后一条，避免连发顶乱 */
        last = cmd;
        while (k_msgq_get(&wifi_cmd_q, &cmd, K_NO_WAIT) == 0) {
            last = cmd;
        }

        switch (last.type) {
        case WIFI_CMD_UP: {
            /* 冷却窗口：刚关机后 300ms 内延迟再起，防止残留事件撞车 */
            int64_t now = k_uptime_get();
            if ((now - last_shutdown_ms) < WIFI_RESTART_COOLDOWN_MS) {
                k_sleep(K_MSEC(WIFI_RESTART_COOLDOWN_MS - (now - last_shutdown_ms)));
            }

#if (WIFI_CLI_FIXED_MODE == WIFI_CLI_MODE_AP)
            /* AP 预清理（幂等），避免 DHCP/AP 残留导致“看起来已起”但实际失败 */
            struct net_if *iface = wifi_iface();
            if (iface) {
                (void)net_mgmt(NET_REQUEST_WIFI_AP_DISABLE, iface, NULL, 0);
                net_dhcpv4_server_stop(iface);
                (void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
                k_sleep(K_MSEC(50));
            }
#endif
            wifi_do_up();
            break;
        }
        case WIFI_CMD_SHUTDOWN:
            wifi_do_shutdown();
            break;
        default:
            break;
        }
    }
}

/* ---------------- 对外 API（给 BLE 调用） ---------------- */
int wifi_cli_init(void)
{
    /* 启动独立控制线程（只需一次） */
    k_thread_create(&wifi_ctrl_thread, wifi_ctrl_stack, WIFI_CTRL_STACK_SIZE,
                    wifi_ctrl_thread_fn, NULL, NULL, NULL,
                    WIFI_CTRL_PRIO, 0, K_NO_WAIT);
    k_thread_name_set(&wifi_ctrl_thread, "wifi_ctrl");
    return 0;
}

int wifi_cli_do_up(void)
{
    /* 去抖：把重复的 UP 合并由线程状态机判断 */
    const struct wifi_cmd cmd = { .type = WIFI_CMD_UP };
    int ret = k_msgq_put(&wifi_cmd_q, &cmd, K_NO_WAIT);
    if (ret) {
        /* 队列满则丢弃一个旧命令，再放入新命令，保证响应 */
        struct wifi_cmd dump;
        (void)k_msgq_get(&wifi_cmd_q, &dump, K_NO_WAIT);
        ret = k_msgq_put(&wifi_cmd_q, &cmd, K_NO_WAIT);
    }
    return ret;
}

int wifi_cli_do_shutdown(void)
{
    /* 关机指令应答迅速：直接入队，线程会立即执行 */
    const struct wifi_cmd cmd = { .type = WIFI_CMD_SHUTDOWN };
    int ret = k_msgq_put(&wifi_cmd_q, &cmd, K_NO_WAIT);
    if (ret) {
        struct wifi_cmd dump;
        (void)k_msgq_get(&wifi_cmd_q, &dump, K_NO_WAIT);
        ret = k_msgq_put(&wifi_cmd_q, &cmd, K_NO_WAIT);
    }
    return ret;
}
