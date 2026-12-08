# 惰性示踪管线交接复核

这是一个离线水力试验回放工具。在已给定体积流量的合成管网中追踪惰性示踪物，无需压力求解。交接人员可以核对出口交付的体积、示踪质量和流量加权化验值，也能沿管存、节点来去流及不在交付窗口的出流查账。样本是人工构造的台架工况。

## 构建与运行

Linux、C++17、CMake 和 Make。ASan 检查使用 Clang。

```sh
cmake -S . -B build -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
build/tracer-handoff fixtures/handoff.plan --check
build/tracer-handoff fixtures/handoff.plan handoff-output
```

`--check` 只核对计划并显示各阶段时间上限、流向和窗口的期望体积。完整运行要求目标目录不存在且其父目录存在。输出发布在所有 CSV 写完后进行。若进程强制中止留下 `.incomplete` 目录，确认无写入者后可选新输出位置继续，或移开遗留目录。已有结果不会被覆盖。

## 补交化验复核

凭证签发后，实验室可补交供料终端的化验读数。复核用三份带来源的输入发起：

```sh
build/tracer-handoff review PLAN VOUCHERS AMENDMENTS REGISTRY_DIR OUTPUT
```

- `PLAN`：原始交接计划（与出凭证时同一份）。
- `VOUCHERS`：已签发凭证，即此前发布的 `receipts.csv`。复核先做一次零改动基线回放，逐行核对凭证的体积、示踪质量、化验值和判定，对不上则拒绝启动复核。
- `AMENDMENTS`：补报文本，记录为空白分隔、支持 `#` 注释。首行为 `amendment-plan 1`，每条补报一行：

| 记录 | 后续字段 |
|---|---|
| `amendment` | 补报编号、供料终端名、化验值 mg/L、仪表有效时刻下限、有效时刻上限、到达时刻（均为整数微秒） |

仪表时钟与计划时钟有已知误差，因此读数的有效时刻以 `[下限, 上限]` 给出；到达时刻只记录报告何时送达，不参与物料归属。复核把与该区间重叠、且该供料终端在期间确有流量的每个阶段都当作一条**合法时序**，分别回放：补报只替换对应阶段该供料端口的边界化验值，所有流量和日历保持不变，因此体积不变、仅示踪质量重分配，每条时序仍走完整的守恒核算。

每条凭证给出三态结论：

- `still_valid`：所有合法时序下凭证都与基线一致。
- `needs_correction`：所有合法时序都偏离凭证、且彼此得到同一个新结果（含判定翻转，如 `accepted` 变 `above_limit`）。
- `inconclusive`：合法时序之间结论不一致，证据不足以确认更正；已签凭证仍作为有效数字保留，两条时序的结果同时附在报告中。

区间跨过换向点时会产生两条合法时序。守恒回放只让补报影响落在其有效时段内的物料：反向阶段注入的示踪剂不可能出现在此前已经关闭的窗口，跨切点的两种物料归属由各时序独立的库存与交付结果区分。

### 提交登记与原始证据

`REGISTRY_DIR/registry.csv` 按补报编号登记内容的 SHA-256 指纹：

- 同一编号、同一内容重复提交：回查上次结论并指出既有复核包，不再发布新目录。
- 同一编号、不同内容：直接拒绝，且不写任何输出。

复核包内的 `baseline/` 逐字保留基线回放的全部原始出料记录（`receipts.csv`、`inventory.csv`、`terminals.csv`、`junctions.csv`、`field.csv`）以及提交复核的 `issued-vouchers.csv`，接收方随时可查。另有 `review-summary.csv`（逐凭证结论）、`review-interpretations.csv`（每条合法时序的交付与判定）和各时序的库存 CSV。发布沿用 `.incomplete` 暂存与原子改名，已有目录不会被覆盖。

## 计划文本

记录按空白分隔，支持 `#` 注释。标识符限 48 个 ASCII 字母、数字、下划线或连字符。名称区分大小写。引用使用先声明的标识符。时间为整数微秒，管段流量为有符号 mL/s，终端流量为非负 mL/s；浓度用 mg/L。

| 记录 | 后续字段 |
|---|---|
| `tracer-plan` | 版本 1 |
| `step` | 最大请求时间步 |
| `node` | 节点名 |
| `pipe` | 管名、名义上游、名义下游、单元数、米、升、初浓度 |
| `seed` | 已声明管名、首单元索引、排他末索引、初浓度。可多次声明相邻但不重叠区间 |
| `supply`、`outlet` | 终端名、节点名。终端类型固定 |
| `period` | 阶段名、持续时间 |
| `flow` | 管名、流量。负流量交换管的进出端，零为停流 |
| `terminal` | 终端名、流量。供料终端再给一个浓度 |
| `end` | 阶段结束 |
| `window` | 凭证名、出口名、开始时间、排他结束时间、最低交付升数、最高 mg/L |

在第一个阶段或窗口前完成几何声明。每阶段完整声明各管段和终端的流量，节点体积必须平衡。节点视为零容积、瞬时混合。反转时管段索引继续从名义上游计，驻留浓度也不重排。同一出口的窗口不能重叠，窗口可以跨阶段，多个出口的窗口互相独立。单元数上限为 262,144，最长 7 天，并受 3 亿单元步预算约束。默认正性步长限制和事件切割可使实际步长小于请求值。

## 交付记录

- `receipts.csv` 保存窗口累计体积与示踪物质量。化验值为累计质量除以累计体积，零体积的化验值留空。先判定零交付，再判定体积不足，最后按上限判定浓度，等于上下限允许。
- `inventory.csv` 记录每阶段每管段的起末库存、真实流向、进入及离开质量和残差。
- `terminals.csv` 记录供料和出料的总量。出口另拆分窗口内与窗口外。
- `junctions.csv` 以每个节点为单位复核管段流入流出与外部供取料，两端的库存区别归属于管段。
- `field.csv` 记录最终浓度，距离从管段名义上游量起，以单元中心表示。

对流求解采用有限体积法、限幅重构及二级时间积分。交付和库存用求解实际消耗的同一通量核算。在管段边界使用边界单元值，网络全域精度会受混合、流向跳变和限幅影响。已有测试使用解析指数曲线、平移脉冲参考和混合节点的独立计算，验证网格加密、时间加密、非负有界性和守恒。

## 资源与检查

```sh
cmake -S . -B build-asan -DCMAKE_CXX_COMPILER=clang++ -DHANDOFF_ASAN=ON
cmake --build build-asan --parallel 4
ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 ctest --test-dir build-asan -V
ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 cmake \
  -DRELEASE="$PWD/build/tracer-handoff" -DASAN="$PWD/build-asan/tracer-handoff" \
  -DINPUT="$PWD/fixtures/resources.plan" -DOUTPUT="$PWD/resource-output" -P tools/acceptance.cmake
```

最后一项对同一大型夹具跑方向反转和终端边界。普通构建按 Linux 的 VmHWM 测整进程峰值，预算 80 MiB。ASan 版本独立运行边界工况。受容器限制只关闭 LeakSanitizer。
