# 物理仿真

`physics/` 接收物理描述、初始姿态和固定步长，维护球体的位置和线速度。`SceneSimulation` 按场景实例索引将位置发布到运行时变换，`GpuScene` 在绘制前同步姿态。两边通过场景变换交换数据。

## 场景配置

每个 `SceneObject` 都显式声明 `physics`。只参与渲染的对象填 `null`。刚体使用 `kind: "rigid"`。动态刚体使用球形碰撞体，静态刚体可用球或无限平面。半径和初始线速度使用场景世界单位，平面法线由对象初始旋转转到世界空间。

```json
{
    "kind": "rigid",
    "motionType": "dynamic",
    "collider": {"kind": "sphere", "radius": 0.24},
    "mass": 1.0,
    "restitution": 0.55,
    "linearVelocity": [0.3, 0.0, 0.0]
}
```

`config/config.json` 中的 `physics` 配置重力、`stepSeconds` 和 `maxSubsteps`。初版用半隐式欧拉积分和接触法向冲量，支持无摩擦的球–平面和球–球碰撞。编辑器的 **Physics** 面板提供播放、暂停、单步和重置，场景打开时处于暂停状态。

本地示例可以选择 `physics_demo` 场景和 `Minimal` 管线，在 **Physics** 面板点 **Play**。

## 渲染同步与验证

姿态变化时更新世界矩阵、法线矩阵、场景包围范围和 TLAS，复用网格的 BLAS。上一渲染帧的矩阵供运动矢量使用。姿态变化会重置算法累积，随后静止的帧可继续累积。首版在交换链取图前同步构建 TLAS。

无窗口脚本可以手动推进 `SceneSimulation`，然后在录制渲染命令前调用 `pipeline.prepareScene()` 同步姿态。

CPU 检查覆盖了球体自由落下、接触反弹、静止和重置。使用本地 `physics_demo` 进行了 64 × 48 的无窗口 Minimal 验证。移动球体改变了 HDR 图像，BLAS 实例得到复用，静止后继续累积，重置后图像恢复到初始结果。
