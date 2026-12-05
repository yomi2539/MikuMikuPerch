#include <mmp/runtime3d/Scene.hpp>
#include "Test.hpp"
using namespace mmp;
RUNTIME_TEST(Scene_instance_renderer_enabled_is_independent_of_shared_asset)
{
    Model model;
    Node node;
    node.name = "Body";
    model.nodes = {node};
    Primitive primitive;
    primitive.node = 0;
    primitive.enabled = true;
    model.primitives = {primitive};
    auto shared = std::make_shared<const Model>(std::move(model));
    Scene a(shared), b(shared);
    CHECK(a.Visible(0));
    a.primitiveEnabled[0] = false;
    CHECK(!a.Visible(0));
    CHECK(b.Visible(0));
    a.primitiveEnabled[0] = true;
    a.nodes[0].active = false;
    CHECK(!a.Visible(0));
}
RUNTIME_TEST(Scene_source_bone_alias_resolves_to_live_face_bone)
{
    Model model;
    Node body;
    body.name = "Head";
    body.path = "body/Head";
    body.alias = 1;
    Node face;
    face.name = "Head";
    face.path = "face/Head";
    face.position = {0, 2, 0};
    model.nodes = {body, face};
    Scene scene(std::move(model));
    CHECK(scene.FindNode("body/Head") == 1);
    CHECK(scene.FindNode("Head") == 1);
    NEAR(TransformPoint(scene.WorldMatrices()[0], {}).y, 2);
}
RUNTIME_TEST(Scene_removed_alias_ancestor_does_not_hide_live_child)
{
    Model model;
    Node removed;
    removed.name = "Neck";
    removed.active = false;
    removed.alias = 1;
    Node live;
    live.name = "Neck";
    Node child;
    child.name = "Hair";
    child.parent = 0;
    model.nodes = {removed, live, child};
    Scene scene(std::move(model));
    CHECK(scene.Active(2));
}
