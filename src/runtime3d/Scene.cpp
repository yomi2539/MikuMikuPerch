// SPDX-License-Identifier: GPL-3.0-only
#include <mmp/runtime3d/Scene.hpp>
#include <functional>
namespace mmp
{
Scene::Scene(Model value) : Scene(std::make_shared<const Model>(std::move(value)))
{
}
Scene::Scene(std::shared_ptr<const Model> value) : model(std::move(value))
{
    if (!model)
        throw AssetError("scene has no model");
    materials = model->materials;
    textures = model->textures;
    Restore();
}
void Scene::Restore()
{
    nodes = model->nodes;
    morphWeights.clear();
    primitiveEnabled.clear();
    for (const auto &p : model->primitives)
    {
        morphWeights.push_back(p.morphWeights);
        primitiveEnabled.push_back(p.enabled);
    }
}
int Scene::ResolveNode(int n) const
{
    size_t visits = 0;
    while (n >= 0)
    {
        if (size_t(n) >= nodes.size() || ++visits > nodes.size())
            throw AssetError("invalid node alias");
        if (nodes[size_t(n)].alias < 0)
            return n;
        n = nodes[size_t(n)].alias;
    }
    return n;
}
bool Scene::Visible(size_t index) const
{
    return primitiveEnabled.at(index) && Active(model->primitives.at(index).node);
}
int Scene::FindNode(const std::string &key) const
{
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].path == key)
            return ResolveNode(int(i));
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].name == key)
            return ResolveNode(int(i));
    return -1;
}
bool Scene::Active(int n) const
{
    size_t visits = 0;
    while (n >= 0)
    {
        n = ResolveNode(n);
        if (size_t(n) >= nodes.size() || ++visits > nodes.size())
            throw AssetError("invalid node hierarchy");
        if (!nodes[size_t(n)].active)
            return false;
        n = nodes[size_t(n)].parent;
    }
    return true;
}
std::vector<Mat4> Scene::WorldMatrices() const
{
    std::vector<Mat4> world(nodes.size());
    std::vector<unsigned char> state(nodes.size());
    std::function<void(size_t)> solve = [&](size_t i) {
        if (state[i] == 2)
            return;
        if (state[i] == 1)
            throw AssetError("cyclic node hierarchy");
        state[i] = 1;
        const Node &n = nodes[i];
        if (n.alias >= 0)
        {
            if (size_t(n.alias) >= nodes.size())
                throw AssetError("alias outside scene");
            solve(size_t(n.alias));
            world[i] = world[size_t(n.alias)];
            state[i] = 2;
            return;
        }
        Mat4 local = n.matrixAuthored ? n.matrix : TRS(n.position, n.rotation, n.scale);
        if (n.parent >= 0)
        {
            if (size_t(n.parent) >= nodes.size())
                throw AssetError("node parent outside scene");
            solve(size_t(n.parent));
            world[i] = world[size_t(n.parent)] * local;
        }
        else
            world[i] = local;
        state[i] = 2;
    };
    for (size_t i = 0; i < nodes.size(); ++i)
        solve(i);
    return world;
}
std::vector<Vertex> Scene::Deform(size_t index) const
{
    if (!posedMeshes.empty()) return posedMeshes.at(index);
    const Primitive &p = model->primitives.at(index);
    auto out = p.vertices;
    const auto world = WorldMatrices();
    for (size_t t = 0; t < p.morphs.size(); ++t)
    {
        float w = morphWeights.at(index).at(t);
        if (w == 0)
            continue;
        const auto &m = p.morphs[t];
        for (size_t v = 0; v < out.size(); ++v)
        {
            if (v < m.positions.size())
                out[v].position += m.positions[v] * w;
            if (v < m.normals.size())
                out[v].normal += m.normals[v] * w;
            if (v < m.tangents.size())
            {
                out[v].tangent.x += m.tangents[v].x * w;
                out[v].tangent.y += m.tangents[v].y * w;
                out[v].tangent.z += m.tangents[v].z * w;
            }
        }
    }
    std::vector<Mat4> palette, normalPalette;
    for (size_t j = 0; j < p.joints.size(); ++j)
    {
        int bone = p.joints[j];
        if (bone < 0 || size_t(bone) >= world.size())
            throw AssetError("skin references missing joint");
        Mat4 m = world[size_t(bone)] * p.inverseBind.at(j);
        palette.push_back(m);
        normalPalette.push_back(Transpose(Inverse(m)));
    }
    Mat4 mesh = p.node >= 0 ? world.at(size_t(p.node)) : Mat4{};
    Mat4 normalMesh = Transpose(Inverse(mesh));
    for (auto &v : out)
    {
        Vec3 position{}, normal{}, tangent{};
        Vec3 t{v.tangent.x, v.tangent.y, v.tangent.z};
        if (palette.empty())
        {
            position = TransformPoint(mesh, v.position);
            normal = TransformVector(normalMesh, v.normal);
            tangent = TransformVector(mesh, t);
        }
        else
        {
            for (size_t n = 0; n < 4; ++n)
            {
                float weight = v.weights[n];
                if (weight <= 0)
                    continue;
                size_t joint = v.joints[n];
                if (joint >= palette.size())
                    throw AssetError("vertex references missing joint");
                position += TransformPoint(palette[joint], v.position) * weight;
                normal += TransformVector(normalPalette[joint], v.normal) * weight;
                tangent += TransformVector(palette[joint], t) * weight;
            }
        }
        v.position = position;
        v.normal = Normalize(normal);
        tangent = Normalize(tangent, {1, 0, 0});
        v.tangent = {tangent.x, tangent.y, tangent.z, v.tangent.w};
    }
    return out;
}
} // namespace mmp
