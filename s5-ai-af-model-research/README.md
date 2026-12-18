# S5 AI 对焦模型 · 装载链解剖与运行期注入可行性研究

> **⚠️ 本仓库的结论来自反汇编与实机探针，尚未做任何实拍验证。**
> 车辆 / 火车 / 鸟是否真的出框、跟焦是否正常，目前无人测过。
> 如果你刷过，请用 [实拍结果回报](.github/ISSUE_TEMPLATE/field-report.md) 填一份——
> 这比任何文档都值钱。

> **本项目与 Panasonic、LumiMod/Luminol、S5助手、lumix-s5-all-in-one 均无隶属或授权关系。**
> 分析在装有第三方固件的机身上完成；本仓库不含任何固件镜像、权重或加解密实现，
> 详见 [NOTICE.md](NOTICE.md) 第 7、8 节。

针对松下 LUMIX S5（MC801 平台，固件 2.9 / 3.0 容器）机内 AI 对焦模型的分析笔记。

起因是一个很自然的需求：既然 [lumix-s5-ai-af-models](https://github.com/Lucas-Qh-Lai/lumix-s5-ai-af-models)
提供了 4 MiB 的替换权重（全主体 / 车辆 / 野生动物 / 小眼），能不能做成一个
**运行期插件，在菜单里像 LUT 一样切换**，不刷固件、不动 flash 分区？

本仓库记录答案，以及为什么是那个答案。

## 结论速览

1. **4 MiB 模型落在 DSP 私有内存 `0x90000000`，ARM 侧只读。** 写入回读恒为 0，
   连同它的中转区 `0x43E00000` 也一样。**在不改固件的前提下**，运行期从 ARM 换模型
   在硬件层面没有落点。
2. **整条装载链跑在 DSP 上**：`flash(0x83xxxxxx) → 0x43E00000 → 0x90000000`。
   这解释了为什么 ARM 侧 BL Hook（`0x067E077A`）在任何用户动作下命中数都是 0。
3. **让模型生效有两条成熟路径**，都不靠运行期写内存：
   - 刷带「卡上取权重 + 槽位掩码路由」的固件（上游 `lumix-s5-all-in-one` + LumiPrism，支持 11 档切换）；
   - 或把权重固化进 `[43] hm_d_nw` 随固件刷入：4 MiB、`flash_addr=0x05040000`、`enc=3`。

> 第 3 条的第一种形态是上游已经做好的，见 `docs/06-related-work.md`。
> 本仓库的工作量集中在第二种，以及把"为什么插件这条路走不通"用实机读数钉死。

顺带产出的两个可复用件：

- `tools/verify_upd.py`：UPD 容器自检（结构 + 外层 CRC32 + 逐分区密文比对），**不含任何加解密实现**。
- 一份经过完整校验的构建报告样例：48 个组件里只动 `[43]`，23 个硬红线分区 0 字节差异。

## 仓库结构

```
docs/01-container-and-partitions.md     UPD 容器结构、组件表字段、48 分区表与硬红线
docs/02-model-loading-chain.md          AF 上下文、init/loader/包装器、地址与头格式
docs/03-why-runtime-injection-fails.md  六轮实机实验的读数与结论（前提：不改固件）
docs/04-bake-model-into-partition-43.md 自备固件的替换流程与刷机铁律
docs/05-open-questions.md               类别路由、44 分区、3 MiB/1 MiB 子模型
docs/06-related-work.md                 上游生态、11 档怎么实现的、该抄哪条路
docs/07-publishing.md                   怎么公开这类项目：发配方，不发成品固件
docs/08-caveats.md                      会悄悄失效的六件事（先看这个再动手）
spec/partition-43-replacement.json      机器可读的替换规格（无二进制、无密钥）
plugins/afcheck.c                       只读诊断插件（判断 [43] 装的到底是哪个模型）
tools/verify_upd.py                     容器自检工具
NOTICE.md                               本仓库刻意不包含什么，以及为什么
```

## 本仓库不提供什么

- 任何固件镜像（含自行构建的 `.bin`）、任何权重文件、任何加解密实现；
- 任何"一键刷机"脚本。

自己动手的路径见 `docs/04`，只改一个分区；公开他人的正确姿势见 `docs/07`。

**动手前请先读 [`docs/08-caveats.md`](docs/08-caveats.md)**——尤其是第 1 节：
第三方工具链升级底座时会把 `[43]` 换回原厂，模型静默失效，而界面上一切正常。

## 快速上手

只想确认手上的 UPD 没被写坏：

```bash
python3 tools/verify_upd.py MC801.upd
python3 tools/verify_upd.py my_build.bin --base official_3.5.0.bin
```

第二条会逐分区告诉你「改了哪几个」，靠的是密文比对（AES-CBC 同明文必得同密文），
所以不需要解密任何东西。改完内容必须重算外层 CRC32，否则相机在
`0x068C697C` 的预派发校验就会拒刷。

## 适用范围

- 机型：`MC801`（S5 系列），容器头 `u_type=0x00010004`
- 固件：2.9 / 3.0 系容器，48 组件布局
- 不覆盖 S5M2 等其他平台，未验证

## 免责声明

改固件有变砖风险。作者不对任何设备损坏、保修失效、数据丢失负责。
刷机前请确认你有可用的恢复卡（`MC801.upd` 官方包 + 盲刷组合键），
并且理解「一旦写 NAND 中途断电，可能无法靠通道 4 救回」。

本仓库不包含、也不再分发松下的任何二进制、密钥或权重文件。
