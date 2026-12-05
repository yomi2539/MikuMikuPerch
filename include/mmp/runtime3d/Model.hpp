// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Math.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
namespace mmp
{
class AssetError : public std::runtime_error
{
  public:
    using std::runtime_error::runtime_error;
};
struct Node
{
    std::string name, path, sourcePath, part;
    int parent = -1;
    int alias = -1;
    Vec3 position{};
    Quat rotation{};
    Vec3 scale{1, 1, 1};
    bool active = true;
    bool matrixAuthored = false;
    Mat4 matrix{};
};
struct Vertex
{
    Vec3 position{}, normal{0, 0, 1};
    Vec4 tangent{1, 0, 0, 1}, color{1, 1, 1, 1};
    // UV0 addresses exported textures. Auxiliary sets retain their authored values.
    std::array<Vec2, 3> uv{};
    std::array<unsigned short, 4> joints{};
    std::array<float, 4> weights{};
};
struct MorphTarget
{
    std::string name;
    float fullWeight = 100;
    std::vector<Vec3> positions, normals, tangents;
};
struct Primitive
{
    int node = -1, material = -1, rootBone = -1;
    int materialSlot = 0;
    bool enabled = true;
    std::vector<Vertex> vertices;
    std::vector<unsigned> indices;
    std::vector<int> joints;
    std::vector<Mat4> inverseBind;
    std::vector<MorphTarget> morphs;
    std::vector<float> morphWeights;
};
struct Texture
{
    struct Level
    {
        unsigned width = 0, height = 0;
        std::vector<unsigned char> rgba;
    };
    std::filesystem::path path;
    std::vector<unsigned char> encoded;
    std::vector<Level> decodedLevels;
    int wrapU = 10497, wrapV = 10497, minFilter = 9729, magFilter = 9729;
    std::optional<bool> sourceSrgb;
};
struct TextureBinding
{
    int texture = -1;
    Vec2 scale{1, 1}, offset{};
};
struct Material
{
    std::string name, shader;
    int renderQueue = -1;
    bool doubleSided = false;
    float alphaCutoff = .5f;
    std::string alphaMode = "OPAQUE";
    std::set<std::string> keywords, disabledPasses;
    std::map<std::string, float> floats;
    std::map<std::string, int> ints;
    std::map<std::string, Vec4> colors;
    std::map<std::string, TextureBinding> textures;
};
struct Model
{
    std::vector<Node> nodes;
    std::vector<Primitive> primitives;
    std::vector<Material> materials;
    std::vector<Texture> textures;
    std::filesystem::path source;
};
} // namespace mmp
