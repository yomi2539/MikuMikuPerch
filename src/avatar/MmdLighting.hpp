// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Math.hpp"
#include <cstdint>
namespace mmp {
struct CharacterLighting {
 Mat4 viewProjection{};
 Vec3 cameraPosition{0,0,-2.3f},cameraViewZ{0,0,-1};
 bool orthographic=false;Vec4 fogProjection{.01f,1000,1,0},screenParams{768,1024,1,0};
 float fieldOfView=25;Vec3 direction{.7399421f,.25881904f,.62088513f};
};
enum class BlendFactor:uint32_t {Zero,One,DestinationColor,SourceColor,OneMinusDestinationColor,SourceAlpha,OneMinusSourceColor,DestinationAlpha,OneMinusDestinationAlpha,SourceAlphaSaturate,OneMinusSourceAlpha};
enum class CompareFunction:uint32_t {Disabled,Never,Less,Equal,LessEqual,Greater,NotEqual,GreaterEqual,Always};
enum class StencilOperation:uint32_t {Keep,Zero,Replace,IncrementSaturate,DecrementSaturate,Invert,IncrementWrap,DecrementWrap};
enum class CullMode:uint32_t {Off,Front,Back};
struct StencilState {bool enabled=false;uint8_t reference=1,readMask=255,writeMask=255;CompareFunction compare=CompareFunction::Disabled;StencilOperation pass=StencilOperation::Keep,fail=StencilOperation::Keep,depthFail=StencilOperation::Keep;};
struct MaterialPass {bool enabled=true,depthWrite=true;CullMode cull=CullMode::Back;CompareFunction depthTest=CompareFunction::LessEqual;BlendFactor sourceColor=BlendFactor::One,destinationColor=BlendFactor::Zero,sourceAlpha=BlendFactor::One,destinationAlpha=BlendFactor::Zero;StencilState stencil{};};
enum class TextureFallback {White,Black,Gray,NeutralValue};
struct PackedTexture {int texture=-1;TextureFallback fallback=TextureFallback::White;};
}
