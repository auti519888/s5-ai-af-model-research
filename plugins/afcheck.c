/* afcheck.s5p — AF 模型只读诊断（判断 [43] 里到底装的是哪个模型）
 *
 * 目标机型: Panasonic Lumix DC-S5 / DC-S5D (MC801) + Luminol 系 3.x 底座（S5P3 ABI v3）
 *
 * 解决什么问题:
 *   换掉 [43] hm_d_nw 之后，相机界面不会有任何变化。如果最后一次"版本更新"刷的是
 *   原厂底座（第三方工具链写卡时会把原厂 [43] 放回卡上），模型会静默回到原厂，
 *   唯一表现是"车 / 火车 / 鸟不再出框"。人在街上举着相机，分不清"没装上"和
 *   "这个角度本来就检测不到"。本插件把那句判断变成屏幕上的一行字。
 *
 * 严格只读:
 *   - 不写任何内存、不碰 flash、不申请堆、不挂 Hook、不注册定时器
 *   - 只读三处: ctx 指针字面量 0x067E0854、ctx+0x0C、以及 DSP 侧模型缓冲的前 48 KiB
 *   - 卸载时没有任何东西需要还原
 *
 * 判据:
 *   模型头 +0x00 = "CDNN"，+0x0C = 0x01C00000(多主体) / 0x00F00000(单人像)，
 *   +0x10 = u16 类数(6 / 2)。头部只能区分"多主体 / 单人像"，区分不了具体是哪份权重
 *   （原厂与 ALLSUB / VEHICLE / WILDLIFE 都是 6 类、头完全一样），所以再加一道指纹。
 *
 * 指纹: FNV-1a 32 位，跑模型缓冲前 0xC000 字节的全部内容。
 *   为什么只取 48 KiB 而不跑完 4 MiB: 读取范围越小越安全，而这 48 KiB 已足以把六个
 *   已知模型完全分开（离线实测六个值互不相同）。注意 SMALL_EYE 与原厂只差 96 字节，
 *   差异点位于 0x856D..0x889C 与 0x33B1E4..0x33BD53，前者落在窗口内，因此也能区分。
 *
 * 已知局限: 只能证明"[43] 换过、类数对"，不能证明"框真的出得来"——后者取决于
 *   program 里的类别路由，只有实拍能验。
 */

#include <stddef.h>
#include "s5_plugin_abi.h"
#include "common/s5_common.h"
#include "common/s5_mem.h"

#define FOURCC_AFCH          0x48434641u /* "AFCH" */

/* AF 全局上下文指针的字面量槽位（反汇编 0x067E0726 起 ldr r5,[pc]） */
#define VA_AF_CTX_LIT        0x067E0854u

#define CDNN_MAGIC           0x4E4E4443u /* "CDNN" */
#define HDR_SIZE_OFF         0x0Cu        /* u32 模型体积 */
#define HDR_CLASS_OFF        0x10u        /* u16 类数 */
#define FP_BYTES             0x0000C000u  /* 指纹覆盖前 48 KiB */

/* ---- 六个已知模型的指纹（FNV-1a / 前 0xC000 字节，PC 侧离线计算） ---- */
#define FP_STOCK             0x7FE35031u /* [43] 原厂多主体, 6 类 */
#define FP_SNG               0xA6B4F9BFu /* [44] 原厂单人像, 2 类 */
#define FP_ALLSUB            0x006EEB7Bu
#define FP_VEHIC             0xFE8CBA97u
#define FP_WILDL             0x61AC1779u
#define FP_SMALEY            0x72C77D89u

#define ITEM_COUNT           6u

static const S5SysSvc *s_sys = 0;
static const S5UiSvc  *s_ui  = 0;

/* 缓存的一次读数（每次 UI 刷新重算） */
static uint32_t s_ctx;
static uint32_t s_buf;
static uint32_t s_magic;
static uint32_t s_size;
static uint32_t s_cls;
static uint32_t s_fp;
static uint8_t  s_fp_ok;

static uint32_t afc_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t afc_rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/* FNV-1a 32 位，逐字节读（-mno-unaligned-access 下也安全） */
static uint32_t afc_fnv(const uint8_t *p, uint32_t n) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0u; i < n; ++i) {
        h ^= (uint32_t)p[i];
        h *= 16777619u;
    }
    return h;
}

static void afc_sample(void) {
    s_ctx   = *(volatile uint32_t *)(uintptr_t)VA_AF_CTX_LIT;
    s_buf   = 0u;
    s_magic = 0u;
    s_size  = 0u;
    s_cls   = 0u;
    s_fp    = 0u;
    s_fp_ok = 0u;
    if (!s_ctx) return;

    uint32_t p = *(volatile uint32_t *)(uintptr_t)(s_ctx + 0x0Cu);
    s_buf = p;
    if (!p) return;

    const uint8_t *b = (const uint8_t *)(uintptr_t)p;
    s_magic = afc_rd32(b);
    if (s_magic != CDNN_MAGIC) return;   /* 不是 CDNN 就别再往里读 */

    s_size = afc_rd32(b + HDR_SIZE_OFF);
    s_cls  = afc_rd16(b + HDR_CLASS_OFF);
    s_fp   = afc_fnv(b, FP_BYTES);
    s_fp_ok = 1u;
}

static const char *afc_verdict(void) {
    if (!s_ctx) return "AF 上下文未就绪";
    if (!s_buf) return "未装载(缓冲为0)";
    if (s_magic != CDNN_MAGIC) return "无模型(魔数不符)";
    if (s_cls == 2u) return "原厂单人像 2 类";
    switch (s_fp) {
        case FP_ALLSUB: return "全主体 6 类";
        case FP_VEHIC:  return "车辆 6 类";
        case FP_WILDL:  return "野生动物 6 类";
        case FP_SMALEY: return "小眼 6 类";
        case FP_STOCK:  return "原厂多主体 6 类";
        case FP_SNG:    return "原厂单人像 2 类";
        default: break;
    }
    return s_fp_ok ? "6 类·指纹未知" : "6 类·未取指纹";
}

static void afc_fmt_verdict(void *ctxv, char *buf, uint32_t cap) {
    (void)ctxv;
    uint32_t pos = 0u;
    if (!buf || cap < 8u) return;
    buf[0] = '\0';
    afc_sample();
    s5_str_append(buf, &pos, cap, afc_verdict());
}

static void afc_fmt_hdr(void *ctxv, char *buf, uint32_t cap) {
    (void)ctxv;
    uint32_t pos = 0u;
    if (!buf || cap < 8u) return;
    buf[0] = '\0';
    if (!s_buf) { s5_str_append(buf, &pos, cap, "空"); return; }
    s5_str_append(buf, &pos, cap, "magic=");
    s5_str_append_hex32(buf, &pos, cap, s_magic);
    s5_str_append(buf, &pos, cap, " sz=");
    s5_str_append_hex32(buf, &pos, cap, s_size);
    s5_str_append(buf, &pos, cap, " c=");
    s5_str_append_u32(buf, &pos, cap, s_cls);
}

static void afc_fmt_fp(void *ctxv, char *buf, uint32_t cap) {
    (void)ctxv;
    uint32_t pos = 0u;
    if (!buf || cap < 8u) return;
    buf[0] = '\0';
    if (!s_fp_ok) { s5_str_append(buf, &pos, cap, "未取到"); return; }
    s5_str_append(buf, &pos, cap, "0x");
    s5_str_append_hex32(buf, &pos, cap, s_fp);
    s5_str_append(buf, &pos, cap, " 前48KiB");
}

static void afc_fmt_ctx(void *ctxv, char *buf, uint32_t cap) {
    (void)ctxv;
    uint32_t pos = 0u;
    if (!buf || cap < 8u) return;
    buf[0] = '\0';
    if (!s_ctx) { s5_str_append(buf, &pos, cap, "ctx=0"); return; }
    s5_str_append(buf, &pos, cap, "ctx=");
    s5_str_append_hex32(buf, &pos, cap, s_ctx);
    s5_str_append(buf, &pos, cap, " buf=");
    s5_str_append_hex32(buf, &pos, cap, s_buf);
}

static void afc_fmt_note(void *ctxv, char *buf, uint32_t cap) {
    (void)ctxv;
    uint32_t pos = 0u;
    if (!buf || cap < 8u) return;
    buf[0] = '\0';
    s5_str_append(buf, &pos, cap, "只读诊断，不换模型不改设置");
}

static void afc_act_refresh(void *ctxv) {
    (void)ctxv;
    afc_sample();
    if (s_ui && s_ui->invalidate) s_ui->invalidate();
    if (s_ui && s_ui->toast) s_ui->toast(afc_verdict(), 2600u);
}

/* ============================================================================
 * 生命周期
 * ============================================================================ */
static int afcheck_on_register(const S5PluginCtx *ctx) {
    if (!ctx || ctx->abi_major != S5_PLUGIN_ABI_MAJOR || !ctx->query_service)
        return -1;

    s_sys = (const S5SysSvc *)ctx->query_service(S5_SVC_SYS, 1u);
    s_ui  = (const S5UiSvc  *)ctx->query_service(S5_SVC_UI,  1u);
    if (!s_ui) return -1;

    s_ctx = 0u; s_buf = 0u; s_magic = 0u; s_size = 0u;
    s_cls = 0u; s_fp = 0u; s_fp_ok = 0u;

    S5UiHandle l1 = s_ui->add_l1_tab("AF检查", FOURCC_AFCH);
    if (l1 < 0) return -10;

    static const S5UiItemSpec items[ITEM_COUNT] = {
        {
            .plugin_fourcc = FOURCC_AFCH, .item_id = 1u, .kind = S5_UI_INFO,
            .flags = S5_UI_FLAG_HIGHLIGHT_ON | S5_UI_FLAG_LIVE,
            .refresh_ms = 800u,
            .label = "判定",
            .format_val = afc_fmt_verdict,
        },
        {
            .plugin_fourcc = FOURCC_AFCH, .item_id = 2u, .kind = S5_UI_INFO,
            .flags = S5_UI_FLAG_LIVE,
            .refresh_ms = 800u,
            .label = "模型头",
            .format_val = afc_fmt_hdr,
        },
        {
            .plugin_fourcc = FOURCC_AFCH, .item_id = 3u, .kind = S5_UI_INFO,
            .flags = S5_UI_FLAG_NONE,
            .label = "指纹",
            .format_val = afc_fmt_fp,
        },
        {
            .plugin_fourcc = FOURCC_AFCH, .item_id = 4u, .kind = S5_UI_INFO,
            .flags = S5_UI_FLAG_NONE,
            .label = "指针",
            .format_val = afc_fmt_ctx,
        },
        {
            .plugin_fourcc = FOURCC_AFCH, .item_id = 5u, .kind = S5_UI_INFO,
            .flags = S5_UI_FLAG_NONE,
            .label = "说明",
            .format_val = afc_fmt_note,
        },
        {
            .plugin_fourcc = FOURCC_AFCH, .item_id = 6u, .kind = S5_UI_ACTION,
            .flags = S5_UI_FLAG_HIGHLIGHT_ON,
            .label = "重新读取",
            .on_action = afc_act_refresh,
        },
    };

    for (uint32_t i = 0u; i < ITEM_COUNT; ++i) {
        if (s_ui->register_item(l1, &items[i]) < 0) return -11;
    }

    afc_sample();
    if (s_sys && s_sys->trace_push) s_sys->trace_push('K');
    S5_SYS_LOG(s_sys, "[afcheck] AF model read-only probe ready\n");
    return 0;
}

static void afcheck_on_deinit(const S5PluginCtx *ctx, s5_deinit_reason_t reason) {
    (void)ctx;
    (void)reason;
    /* 无 Hook、无定时器、无堆分配：没有需要还原的东西 */
}

static const S5PluginDesc g_afcheck_desc = {
    .magic           = S5_PLUGIN_DESC_MAGIC,
    .abi_major       = S5_PLUGIN_ABI_MAJOR,
    .name            = "afcheck",
    .flags           = S5_PLG_FLAG_NONE,
    .on_register     = afcheck_on_register,
    .on_config_ready = 0,
    .on_deinit       = afcheck_on_deinit,
};

__attribute__((section(".text.s5_plugin_entry")))
const S5PluginDesc *s5_plugin_entry(void) {
    return &g_afcheck_desc;
}
