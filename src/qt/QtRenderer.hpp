// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QImage>
#include <QSize>
#include <filesystem>
#include <memory>

namespace mmp
{
struct Vec3;
struct CharacterState;
struct CharacterLighting;
namespace qtapp
{
struct Camera
{
    float yaw = 0, height = .85f, distance = 4.5f, pan = 0;
};

// Create, render and destroy on the GUI thread. The returned image owns its pixels;
// large requested frames use a smaller backing image with the same aspect ratio.
class QtRenderer
{
  public:
    explicit QtRenderer(const std::filesystem::path &shaderDirectory);
    ~QtRenderer();
    QtRenderer(const QtRenderer &) = delete;
    QtRenderer &operator=(const QtRenderer &) = delete;
    void setMotionBlur(bool enabled);
    void setFrameOrigin(QPointF position);
    void setQuality(bool selfShadow, int samples);
    void setMaterialOptions(int maximumTextureSize, float outlineScale);
    static Camera frameModel(const CharacterState &, QSize, float yaw = 0);
    static QPointF projectPoint(const CharacterState &, Vec3 nativePoint, QSize, const Camera &);
    QImage render(const CharacterState &, CharacterLighting, QSize, const Camera & = {});

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace qtapp
} // namespace mmp
