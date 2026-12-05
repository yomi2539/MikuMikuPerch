# 插件与 SDK

MikuMikuPerch 自带 PMX 提供者。其他模型类型、专属动作和设置窗口由独立插件工程提供。

## 构建与安装 SDK

主程序需要 C++20、CMake 3.24+、最低 Qt 6.8 LTS、GLM、Bullet 和平台窗口依赖。单独构建 SDK 时也要求 Qt 6.8 或更新版本。

```sh
cmake -S /path/to/MikuMikuPerch -B /path/to/host-build -DCMAKE_BUILD_TYPE=Release
cmake --build /path/to/host-build --parallel 4
cmake --install /path/to/host-build --prefix /path/to/perch
```

独立插件通过 `find_package(MikuMikuPerchSDK CONFIG REQUIRED)` 查找 SDK，公开目标为 `MMP::PluginSDK` 和可选的 `MMP::Runtime3D`。使用与宿主匹配的 Qt、编译器 ABI 和 SDK 接口编号构建。

## 插件包与命令

插件包放在 `plugins/<plugin-id>/`，包括动态库、`plugin.json`、资源和声明文件。程序搜索应用目录与用户数据目录的 `plugins/`。开发时可用 `MMP_PLUGIN_PATH` 增加目录，多个目录使用系统路径分隔符。

```sh
/path/to/perch/MikuMikuPerch --plugin-command manage
/path/to/perch/MikuMikuPerch --plugin-command example.plugin/open
```

「插件…」窗口显示状态、路径和加载错误；启用状态在下次启动生效。接口不匹配、重复 ID 或初始化失败会显示为加载错误，内置 PMX 保持可用。专属功能由插件注册。

插件可在 `plugin.json` 和内嵌元数据中声明依赖，两者必须一致：

```json
{
  "id": "example.plugin.world",
  "dependencies": ["example.plugin"]
}
```

宿主在所有搜索目录中收集插件包后按依赖顺序初始化，依赖先于使用方加载；缺少依赖、依赖被禁用、依赖初始化失败或存在循环依赖时，宿主会记录包含依赖 ID 的错误并禁用加载该插件，不会调用其初始化。依赖不是插件自身逻辑，插件无需自行检查其他插件是否加载。

## 开发接口

```mermaid
flowchart LR
    Host[桌面宿主与陪伴服务] --> SDK[Avatar 与 Plugin SDK]
    SDK --> PMX[内置 PMX]
    SDK --> Extension[独立模型插件]
    PMX --> Rig[可选 Runtime3D]
    Extension -.按需使用.-> Rig
```

`Avatar` 提供状态更新、渲染和重置。渲染返回透明 QImage、同帧归一化锚点和逻辑像素输入区。使用 `RenderRequest::pixelSize()` 分配图像以遵守像素预算与 DPR；宿主将图像映射回逻辑尺寸。

`AvatarInput` 提供活动状态、注视、口型、表情和桌面运动。口型权重范围为 0～1；注视 yaw/pitch 使用弧度；速度、加速度使用 Qt 屏幕逻辑像素，Y 向下。只有声明坐窗/挂窗能力的角色才获得对应操作。

`Avatar::SetDesktopGravity(bool)` 控制宿主的桌面重力，`DesktopGravityEnabled()` 查询当前状态，默认开启。插件可在创建角色时调用 `SetDesktopGravity(false)`，让角色保持桌面放置或拖动后的位置；运行中关闭会立即停止下落，重新开启后恢复下落。此开关独立于 `SetPhysics()` 的模型内部物理。

骨架并非基础要求。三维插件可通过 `Humanoid3D` 使用通用姿态层；其他模型可提供自己的 `MotionPlayback`。动作准备由目标的 `prepare()` 返回不透明 `MotionRef`。新能力使用独立 `Q_DECLARE_INTERFACE` IID，经 `Avatar::extension()` 查询。

提供者的 `load()` 负责可取消的 CPU 工作；使用 `adoptAvatar()` 交付无 QObject 父对象的共享角色。图形上下文、渲染和界面在 GUI 线程创建/调用。窗口通过 `HostServices::registerWindow()` 登记。插件从上下文获得独立配置、数据与资源目录，自行定义模型格式、命名映射和专属存档规则。

## 通用联动测试

主程序提供 `mmp_host_integration_test` 测试驱动。插件工程提供 JSON 配方，声明模型、插件包、命令、控件和保存结果；测试驱动不包含具体插件的格式、控件名或存档字段。配方与测试注册由插件工程拥有。

本工程还包含真实加载的软件 2D 测试插件，验证透明输入、锚点、口型、缩放、坐窗能力和桌面运动。它不链接 Runtime3D，也不创建 OpenGL 上下文。
