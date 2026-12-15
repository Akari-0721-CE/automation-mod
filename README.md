# Automation 无限滑块（本地自用）

给 Steam 游戏 **Automation**（UE 4.27，appid 293760）去掉设计器滑块的数值上限。
纯本地 DLL 代理方案，不改游戏文件、不产生 pak mod。

## 安装

1. 把 `XINPUT1_3.dll` 复制到：
   `...\Automation\UE427\AutomationGame\Binaries\Win64\`
2. 用 `Play DX11.bat` 启动游戏（或自己给 exe 加 `-d3d11`）。

`Play DX11.bat` 和 `build.bat` 会自动部署/启动的前提是设置环境变量 `AUTOMATION_WIN64`
指向游戏的 `Binaries\Win64` 目录；未设置时 `Play DX11.bat` 会提示退出，
`build.bat` 只编译不复制。

## 卸载

删除这两个文件即可（游戏目录里）：

- `UE427\AutomationGame\Binaries\Win64\XINPUT1_3.dll`
- `UE427\AutomationGame\Binaries\Win64\steam_appid.txt`（本方案添加，用于直启）

## 按键

| 键 | 作用 |
|---|---|
| F7 | 数学补丁模式：`gated`（默认，只放宽 0~1 归一化限制）↔ `legacy`（旧版全量放开，会坏相机） |
| F8 | 开关（含数学补丁恢复） |
| F9 | 倍率 1 → 4 → 9（数值上限约 3x / 9x / 19x） |

日志：`Binaries\Win64\modlog.txt`（`math=` 字段显示当前模式）

## 修复记录：相机被强制仰视（2026-11）

旧版把 `execFMin` 的 `minss` 直接 NOP 掉，导致 `FMin(A, B)` 永远返回 B。
相机蓝图里典型写法是 `FMin(Pitch, 俯仰上限)`，于是俯仰角被替换成上限值 =
**一拖动视角就强制仰视**；`execFClamp` 那时也被全局取消上限，镜头能翻过头。

现在改为**受限补丁**（默认 `gated`）：

| 函数 | 默认行为 |
|---|---|
| `execFClamp(v, 0, 1)` | 放宽为返回 `v`（允许超过 1），其他边界（±89 等）保持原样 |
| `execFMin(x, 1.0)` | 放宽为返回 `max(x, 1.0)`，其他 `Min` 计算保持原样 |

如果发现某个滑块又被卡住，按 **F7** 切到 `legacy`（= 旧的全量放开，但相机问题会回来），
把当时的功能跑完后按 F7 切回即可；也欢迎把 `modlog.txt` 发来，可按真实数值再收紧规则。

## 为什么必须 `-d3d11`

部分环境下游戏用 D3D12 启动会在驱动层（`nvwgf2umx` / `D3D12Core`）崩溃，
与 mod 无关；DX11 稳定。

## 已知限制

- **缸径 / 冲程 / 转速限制** 仍然封顶：这三个不是 UI 限制，是引擎计算器 Lua 里的
  型号（engine family）物理限制（`CEngineCalculator_Main.lua` 的 `Restrictions` /
  气门浮动），当前方案不动它。
- 拉太狠（超过约 3 倍）会让引擎计算器抛 Lua 错误（`attempt to perform arithmetic on a nil value`），
  建议先存档再玩。
- 直接启动时 Steam 创意工坊 mod 不会挂载，缺 mod 的车会提示 missing mods；
  需要工坊内容时请从 Steam 正常启动（但那样又是 D3D12，见上）。

## 原理（4 处改动）

| 位置 | 改动 |
|---|---|
| `SCamsoRangeSlider::SetMinMaxVal` | 跳板：范围左右各放宽 factor 倍 |
| `SSlider::SetMinAndMaxValues` | 整体替换：同样放宽（UMG 滑块是 0~1 归一化） |
| `UKismetMathLibrary::execFClamp` | `gated`：仅当边界是 (0,1) 时把上限放宽；其他 Clamp 原样 |
| `UKismetMathLibrary::execFMin` | `gated`：仅当结果落在 1.0 时放宽；其他 Min 原样 |

`gated` 模式通过写入 `.text` 里的 `0xCC` 空洞实现两个小桩（stub），
补丁点用 `E9` 跳到桩里判断后再跳回；`F7` 可在 `legacy`（旧的暴力版）之间切换。

## 重新编译

```
pip install ziglang
build.bat
```

预编译的 DLL / PDB / LIB 等二进制产物不在仓库内，请自行编译。

## 注意

- RVA 常量是**针对当前游戏构建**硬编码的；游戏更新后
  `prologue mismatch` 会出现在日志里，需要从游戏的 PDB 重新取偏移。
- 游戏自带未剥离的 PDB（约 872 MB），符号/行号齐全，找偏移很容易。
- DLL 无签名，部分杀软可能报毒；源码就在本目录，可自行审阅后编译。

## 目录

- `xinput1_3.c` / `trampoline.h` — 源码
- `build.bat` — 编译脚本（可选自动部署）
- `Play DX11.bat` — DX11 启动脚本
