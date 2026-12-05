# 本地 VMD 播放的左右边界适配

## 目标

本地 VMD（打开播放、音乐同步、偶发、点击等走 `PetMotion` shot 的动作）播放时，桌宠窗口宽度要能容纳当前姿态的左右包围盒，避免模型顶到屏幕左右边界或被窗口截断。水平位移仍然可见，不改成镜头跟随。

## 范围

- 覆盖 `PetMotion::playing()` 为真的 shot，以及已有 `clipReach()>0` 的内置 gesture clip。
- Walk/Run/Window/Face 等已有专门移动或表情逻辑的槽位不在本次范围。
- 非 shot 采样的自定义 Idle VMD 暂不覆盖。

## 约束

- 复用 `Character::Bounds()` 的当前姿态包围盒（host 单位）和 `pixelsPerModelUnit()`。
- 窗口只增不减直到 shot 结束，结束后恢复 `height * 4 / 5`；以脚底中心为锚，perched 时 `alignOnWindow()`。
- 宽度上限为 `max(normal, area.width())`；非 `Character` avatar 时退回现有 `clipReach()` 逻辑。
