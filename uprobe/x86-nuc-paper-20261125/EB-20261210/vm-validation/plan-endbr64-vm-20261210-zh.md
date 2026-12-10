# endbr64 模拟：VM 测试方案（12-10 草案，未开工）

目的：折中方案里"启示能落地"的那一个改进。主线到 v7.4-rc6 仍单步执行函数入口的 endbr64（prewrite-checks-20261210-zh.md 第 1 项）。在论文里它是第 1 条结论的启示和支撑证据，不是主贡献。

## 已有的东西（/home/y/src/vmkernel）

- 补丁 endbr-emulate.patch：在 branch_setup_xol_ops 里把 f3 0f 1e fa 当 NOP 模拟，模块参数 emulate_endbr 开关（同一个内核镜像，开和关之间没有布局差异）。
- 内核 Debian 6.12.118；VM：QEMU/KVM，7 个 vCPU 钉在宿主 CPU 上，无网卡，根文件系统是测量用的容器镜像，只读 9p。
- 已跑过四个 session：main（12-07，预测非盲）、calib（12-08/09，预注册）、sig（12-09，预注册）、trap（12-09，预注册）。结论：checked Tern / 模拟 endbr64 的批量内核 ≈1.02；VM 的两个偏差（唤醒更贵、陷入更便宜）基本抵消，净修正 ×1.000–1.007。

## 第 0 步：用现有数据就能做的（不占机器）

- VM 里同一内核开关前后，批量内核每事件差 Kb0 − Kb1 = 5.672 ± 0.040 µs（calib）。按 VM 微基准预测：1.5 个入口/事件 × (3,367 − 416) ns = 4.43 µs。实测是预测的 1.28 倍。
- 含义：VM 里应用内的单步比微基准还贵，所以 **VM 测不出裸机上的份额**，71% 只能继续写"估算"；要变成实测，只能在裸机上测（见第 4 步）。这一点写进论文的局限。
- VM 能可靠回答的是：模拟以后的公平基线比值（这个比值里没有单步，只受已校准的两项偏差影响）、补丁对不对、换内核版本是否还成立、换负载是否还成立。

## 第 1 步：补丁正确性（VM，不计时）

- 跑内核自带的 uprobe 测试（tools/testing/selftests/bpf 的 uprobe、uretprobe、uprobe_multi 相关用例），开关开和关各一遍，结果应完全相同。
- 自写定向测试：用 -fcf-protection 编译的函数，在入口 endbr64 上挂 uprobe 和 uretprobe，检查返回值、通用寄存器、flags、栈指针不变；同一函数多个探针；attach 后 fork/exec；和 push、NOP 探测点混用。
- 写清前提：用户态 IBT 在 Linux 上没有启用，所以 endbr64 没有架构效果；将来启用 IBT 时要么处理 IBT 状态，要么按 Poimboeuf 的思路把探测点挪到 endbr64 之后。

## 第 2 步：移植到主线并复测（VM，计时，预注册）

- 把补丁移植到投稿前最新的主线版本（现在是 v7.4-rc6；本地 /home/y/src/linux 是 v7.2 的浅克隆，要另外下载新版本源码）。配置沿用 6.12 的做法。
- 腿：B、Kb0、Kb1、K1、Dall、Dallpc、DallpcCS、Olpc；20 轮轮转 × 10 s，钉核、暂停定时器、检查测量锁，和 calib 一样。
- 先写哈希预测，再跑任何冒烟（冒烟只检查能不能跑，不看比值）。预测可以基于 6.12 的结果，写明是复现型预测。
- 回答三个问题：主线不打补丁时仍然付这笔单步（Kb0 vs Kb1）；打补丁后 checked Tern / Kb1 是否仍约 1.02；6.12 以后的 uprobe 改动（NOP 模拟、optimized uprobes 等）对 sslsniff 的函数入口探针没有影响。
- 这一步同时削弱"内核只测了 6.12"这条局限。

## 第 3 步：换一个负载（VM，计时，预注册）

- HAProxy（每 CPU 一个线程的配置，镜像 bpftime-ssl-haproxy:x86-20261126），同样的腿和流程。回应"VM 结果只有 nginx"。
- 可以和第 2 步放在同一个 session（同一内核），也可以只在主线内核上做。

## 第 4 步（可选，需要你提供机器）：裸机

- 需要一台能重启进自编内核的 x86 机器（NUC 是远程服务器，不能重启）。
- 测应用内开关前后的差（Kb0 − Kb1），把 71% 从"估算"变成"实测"；同时测 checked Tern / Kb1 的裸机值，去掉 VM 这一层。
- 这是唯一能让头条那句"约 71%"不带"估算"的办法。

## 第 5 步（可选，对外，需要你决定）：提交上游

- 把补丁整理成去掉模块参数的版本发到 LKML。
- 注意双盲：投稿期间公开发补丁可能暴露作者身份，建议等审稿结果出来后再发，或发的时候不提论文。这一步是对外发布，必须你点头。

## 需要你同意的

- 第 1–3 步要在 NUC 的 VM 里编译和启动新内核（你之前说这类工作先放一放）；每次都会先检查测量锁、暂停并恢复维护定时器、确认宿主网络不变，和之前四个 VM session 一样。
- 第 4、5 步只有你提供机器或点头才做。

## 第 4 步细化（12-10）：裸机实测的三种做法

要测的量：裸机上同一内核、开关打开和关掉时，批量内核每事件的差（Kb0 − Kb1），对照估算的 1.38 µs；顺带测 checked Tern / Kb1 的裸机值。

- **A. NUC 上用 livepatch，不重启（推荐）。** 本机 6.12.113+deb13-amd64：CONFIG_LIVEPATCH=y，/sys/kernel/livepatch 存在，Secure Boot 关、lockdown none、模块签名不强制（加载未签名模块会打 taint 标记）。branch_setup_xol_ops 被内联，kallsyms 里只有 arch_uprobe_analyze_insn，所以用 kpatch-build 从源码补丁生成 livepatch 模块（Debian 有 kpatch / kpatch-build 0.9.10；需要 linux-image-6.12.113+deb13-amd64-dbg 和与运行内核完全同版本的 6.12.113 源码，本地 linux-source 是 6.12.118，要另取）。好处：和已有全部裸机数据同一台机器、同一个内核二进制；开关在同一 session 里切换，可以配对轮转，没有布局差异；每次命中走的还是原内核代码，只有 attach 时分析指令经过 livepatch。风险：模块有 bug 会让远程服务器宕机，要有人去按电源。对策：先在 VM 里启动同一个 Debian 6.12.113 内核镜像加载同一模块，跑正确性测试和陷入微基准；裸机上只在测量 session 内启用，结束即禁用卸载。加载内核模块到运行中的远程服务器需要用户明确同意。
- **B. NUC 重启进打补丁的内核。** 需要有人在现场（或有带外管理），用 grub-reboot 一次性启动，失败时下次上电回到原内核。重启期间 tailnet DNS（smartdns）中断。补丁内核开关关掉时等于原内核行为，但它是另一个构建，已有数据要全部在新内核上重测。
- **C. 另一台能重启的 x86 机器。** 要搭整套测量环境；好处是多一台 x86，回应"只有一台机器"；份额是那台机器的值。

## livepatch 的安全做法（12-10）

现状（只读查得）：kernel.panic=0、panic_on_oops=0、softlockup/hardlockup_panic=0，即出错会一直挂着；nmi_watchdog=1；有硬件看门狗 wdat_wdt（/dev/watchdog0），systemd RuntimeWatchdog 未启用；tainted=0。

1. 补丁范围最小：只改 attach 时的指令分析（arch_uprobe_analyze_insn），开关默认关；关着时模块加载了也和原内核行为一致。kpatch-build 输出要确认只改了这一个函数。
2. 先在 VM 里用同一个 Debian 6.12.113 内核二进制加载同一个 .ko：加载/卸载、启用/禁用反复多次；uprobe 自测和定向正确性测试；挂/摘探针循环、多线程、fork/exec 压力。
3. 上 NUC 时只在测量 session 内（持测量锁）加载，脚本用 trap 保证退出时禁用并卸载；不装进 /lib/modules，不开机自动加载。
4. 自动恢复：session 期间临时设 kernel.panic=10、panic_on_oops=1、softlockup_panic=1、hardlockup_panic=1，结束后恢复为 0。万一出 oops 或死锁，10 秒后自动重启回原内核（模块不会再加载），远程访问自己恢复，代价是 tailnet DNS 中断约一分钟。硬件看门狗作为可选的额外一层，默认不开。
5. 挑你能联系上人去实验室的时段做，防止出现上述机制都兜不住的完全卡死。
6. 副作用：加载未签名的 livepatch 模块会设置 taint 标记，直到下次重启；只影响内核 bug 报告，不影响测量。
- 12-10 用户决定并已执行：kernel.panic=10 永久打开（/etc/sysctl.d/90-panic-reboot.conf，已生效）。panic_on_oops、softlockup_panic、hardlockup_panic 保持 0，只在 livepatch 测量 session 内临时设 1，结束恢复。

## 12-10 VM 验证结果（详见 /home/y/src/livepatch-endbr/README.md）

- kpatch-build（Debian 0.9.10 和上游 master）都拒绝 CONFIG_X86_KERNEL_IBT=y，livepatch 走不通。改用小内核模块 endbr_emu：kretprobe 挂在 arch_uprobe_analyze_insn，enable=1 时把恰好是 f3 0f 1e fa、本该单步的 uprobe 改写成内核对 0x90 NOP 的模拟（和补丁同一个决定）；只在 attach 时起作用，命中走的是原内核代码；模块常驻，用 enable 参数切换。
- 在 VM 里启动和 NUC 完全相同的 Debian 6.12.113 内核二进制，5 轮测试全部通过：正确性（参数寄存器、返回值、标志位、多线程 6 CPU 同时命中、fork+exec、fork 不 exec、uretprobe）；直接读出的模拟字段（ilen 4、opc1 0x90、offs 0）和 IP 前进 4；模拟时单步路径计数为 0；三种负对照不被改写；6 线程持续命中时挂/摘 30 次（230 亿次调用 0 错）；命中中卸载；错误参数和表内偏移地址被拒绝；漏触发 0；dmesg 无告警；taint 只有 O|E。每次启动前后宿主网络不变。
- 两位独立审查：内核安全"可以加载"；测试覆盖"补完再上"，所提各项已补测通过。缺口：VM（6.12 宿主上的 KVM）不暴露 CET，IBT 路径只做了静态检查，NUC 上加载后先看 dmesg。
- 裸机 session 还要做（审查意见）：会前从 nginx 镜像取出 libssl，记录 build-id/sha256，用 objdump 核实 sslsniff 各探测入口以 endbr64 开头并预登记 K；每组切换流程（停 sslsniff、确认无残留 uprobe、切 enable、记录 analyzed/converted、重启 sslsniff 再记录；converted 增量必须等于 K）；计时窗口外的审计窗口（kprobe 计数 arch_uprobe_pre_xol / branch_emulate_op）；先在裸机跑一遍 lpt 冒烟；中止条件（insmod 失败、WARN/BUG/Oops/CP、taint 多出 W/D、missed>0、converted≠K、attach 超时、nginx 出错）；session 期间临时打开 panic_on_oops 等三项并在 trap 里恢复。
