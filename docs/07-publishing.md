# 怎么让别人也能做，而自己不被追责

结论先说：**这个项目可以公开，但公开的应该是"配方"，不是"成品固件"。**

差不多每个逆向项目走到这一步都会遇到同一个问题：自己机器上验证通过了，想造福别人，
于是把 90 MB 的 `.bin` 挂上 Releases。这一步是整条链上风险最集中的动作，而且没有收益——
真正需要它的人，用下面的方法十分钟就能自己生成一个只属于他自己的。

## 1. 为什么整包不能发

不是"谨慎"，是四条各自独立成立的理由。

**(1) 90 MB 里 45 个分区不是你的作品。**
`[3] program`（16.7 MB）、`[30] rootfs1`、`[31] rootfs2`（各 3 MB / 10 MB）、启动三段
`loader1..3`、`zimage`、`osdover`/`osddata`（合 21 MB）都是松下的代码。你只改了 4 MiB 的
一个分区，发行整包等于发行他们的固件。

**(2) 它会带上你机身的私货。**
容器里还有 `eep_ow_a` / `eep_ow_b` / `eep_adj` / `eep_fix`（校准）、`history`、
`lens_hist`（使用与镜头历史）、`ninsho_db`（认证库）、`menu_save`。
公开发布 = 公开你这台机器的校准值与使用痕迹；别人刷了 = 他的机器继承了你的校准。

**(3) 关掉 ECDSA 验签的成品，性质不同。**
自编译固件要刷入必须绕开签名校验。工具链里有这一步是一回事，**把绕开之后的成品发出去**
是另一回事——后者在很多辖区被单独认定为规避技术措施，跟"讨论原理"不是一个量级。

**(4) 刷坏的是别人的相机。**
说明书写得再细，也会有人跳过校验直接刷。成品发布者在这类纠纷里是最容易被指的那一方，
免责声明挡不住。

## 2. 可以发什么（三种形态，按推荐度）

### 形态 A：配方 + 自检工具 ← 本仓库现状

已经具备：`docs/01`~`06`、`spec/partition-43-replacement.json`、`tools/verify_upd.py`。
别人拿**自己买的官方固件**，按 `docs/04` 的流程用一个可信打包器重建，再用
`verify_upd.py --base` 自查"差异集是否恰为 `[43]`"。

责任边界清晰：他没有拿到你的任何二进制，你也没有替他做那个决定。

### 形态 B：补丁规格（machine-readable）

`spec/partition-43-replacement.json` 就是把"改哪儿、改成什么、必须满足什么"写成了
机器可读的形式。它不含密钥、不含可执行逻辑，但足够让懂行的人写三行脚本完成替换，
也足够让审阅者一眼看出你只动了一个分区。

这是替代"发成品"的最佳折中：**给约束，不给产物。**

### 形态 C：回馈上游

上游 `lumix-s5-ai-af-models` 是 Apache-2.0、`lumix-s5-all-in-one` 是 MIT，两者都在
收社区 PR。把你的 `docs/04` 压成一节 "Baking a model into partition 43 on a
third-party base"，提给他们。好处是：想刷的人在**已经被广泛信任的仓库**里拿到方法，
而不是在某个陌生人的 Releases 里下一个 90 MB 的未知文件。

### 形态 D：发自己的小插件（可以，且推荐）

如果插件是**你自己写的、只读的、不含任何加解密**，那它跟"发固件"完全不是一回事：
2 KB 的 `plugins/afcheck.c`（编译出 2.4 KB 的 `.s5p`）随 Release 附件发出去没问题。

界线很清楚：

| 发 | 不发 |
|---|---|
| 你写的诊断/读取插件源码 | 任何 `.bin` 固件镜像 |
| 编好的几十 KB 自有插件 | 含松下代码的分区切片 |
| 分区结构与判据 | 权重文件、AES 密钥、打包器 |

仓库里 `.gitignore` 仍然挡着 `*.s5p`，所以插件走 **Release 附件**，不进版本库正文——
这样正文永远是一份纯文本的研究记录，谁 clone 下来都不会误拿一个可执行文件。


## 3. 具体怎么做

### 3.1 仓库这边（五分钟）

```bash
cd publish/s5-ai-af-model-research
git add -A && git commit -m "docs: publishing policy + machine-readable patch spec"

# 在 GitHub 网页建空仓库（不要勾 README/gitignore/LICENSE）
git remote add origin https://github.com/<你的账号>/s5-ai-af-model-research.git
git push -u origin main
```

**发版时不要挂大文件。** 需要版本号就打个 tag，说明里写"本仓库不提供任何固件镜像"：

```bash
git tag -a v0.1.0 -m "analysis notes + verify tool; no firmware images shipped"
git push origin v0.1.0
```

若担心有人误传大文件，仓库根目录留一条 `.gitignore`，并在 GitHub 上开
**Settings → Rules → 阻止超过 10 MB 的文件**（或 pre-commit 钩子拦 `*.bin`）：

```gitignore
*.bin
*.BIN
*.upd
dist/
work/
```

### 3.2 发布前自查清单

- [ ] `git ls-files` 里没有 `*.bin` / `*.BIN` / `*.upd`，总大小 < 1 MB
- [ ] README 首段写明：不含固件、不含权重、不含加解密实现
- [ ] `NOTICE.md` 已说明为什么不发（本文件第 1 节可整段引用）
- [ ] 所有涉及"绕开验签"的描述只讲现象与判据，不给操作步骤
- [ ] 引用上游数字处标注了出处与许可
- [ ] `verify_upd.py` 在新机器上跑通一次（它只需要 python 标准库）

### 3.3 别人来问"能不能给我一份"时

标准回复：

> 不发。你这台机器的官方固件我只用来看结构，不往外传。
> 你按 `docs/04` 用**你自己**那份官方包重建，然后用 `verify_upd.py --base` 比一次——
> 如果差异集不是恰好 `{43}`，别刷。

这句话同时解决了三个问题：不发行、不担责、且对方的到的东西比你的成品更安全
（因为他刷的是自己机器的校准数据）。

## 4. 给上游的 PR 文案（可直接用）

```markdown
### Add: baking a model into partition 43 on a third-party base

This adds one doc that describes a path that doesn't require this project's
firmware: replacing `[43] hm_d_nw` in place, on a base you already run.

Why it may be useful:
- `S5_AF.S5P` needs the all-in-one base; users on other Luminol-derived bases
  (which replace `[3] program`) currently have no supported way to try the models.
- It's one partition, `enc=3`, `flash_addr=0x05040000`, 4 MiB, same shape as stock.
- Acceptance is mechanical: diff against your own official image must be exactly `{43}`.

What's included: container layout, the two header fields the loader checks
(`+0x0C`, `+0x10 u16`), why `[44]` must stay 2-class, and a stdlib-only
verification script that does **not** implement any crypto.

What's NOT included: no firmware images, no weights, no keys, no packer.
```

---

## 5. 一句话总结

**能力已经在上游开源了（MIT，含打包器），你不需要再发一遍。**
你能贡献的、也只有你能贡献的，是"在原厂底座上固化一个分区"这条路的知识和判据。
把这部分写清楚，比挂一个 90 MB 的文件让别人去赌，价值高得多，也安全得多。
