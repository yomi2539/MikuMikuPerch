// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/sdk/Export.hpp>
#include "Model.hpp"
#include <memory>
namespace mmp
{
class MMP_RUNTIME_API Scene
{
  public:
    explicit Scene(Model value);
    explicit Scene(std::shared_ptr<const Model> value);
    std::shared_ptr<const Model> model;
    std::vector<Node> nodes;
    std::vector<std::vector<float>> morphWeights;
    std::vector<bool> primitiveEnabled;
    // Instance resources permit recolouring a shared immutable mesh.
    std::vector<Material> materials;
    std::vector<Texture> textures;
    // World-space output of a native model solver (PMX SDEF/QDEF, morphs and physics).
    std::vector<std::vector<Vertex>> posedMeshes;
    std::vector<Mat4> WorldMatrices() const;
    std::vector<Vertex> Deform(size_t primitive) const;
    int FindNode(const std::string &pathOrName) const;
    bool Active(int node) const;
    bool Visible(size_t primitive) const;
    int ResolveNode(int node) const;
    void Restore();
};
} // namespace mmp
