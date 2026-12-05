// SPDX-License-Identifier: GPL-3.0-only
#include "QtRenderer.hpp"
#include "Character.hpp"
#include "Paths.hpp"
#include "MmdLighting.hpp"
#include "../third_party/TgaLoader.hpp"
#include <QFile>
#include <QCoreApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QScopeGuard>
#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <numbers>

namespace mmp::qtapp
{
namespace
{
using GL = QOpenGLExtraFunctions;

auto activate(QOpenGLContext &context, QOffscreenSurface &surface)
{
    auto *previous = QOpenGLContext::currentContext();
    auto *previousSurface = previous ? previous->surface() : nullptr;
    if (!context.makeCurrent(&surface))
        throw AssetError("Cannot activate the character renderer's OpenGL surface");
    return qScopeGuard([&context, previous, previousSurface] {
        if (previous && previousSurface) previous->makeCurrent(previousSurface);
        else context.doneCurrent();
    });
}

QString filename(const std::filesystem::path &path)
{
    return QString::fromStdU16String(path.u16string());
}

void checkGL(GL &gl, const char *operation)
{
    const GLenum error = gl.glGetError();
    if (error != GL_NO_ERROR)
        throw AssetError(std::string(operation) + ": OpenGL error " + std::to_string(error));
}

GLuint compileShader(GL &gl, const std::filesystem::path &path, GLenum stage)
{
    QFile file(filename(path));
    if (!file.open(QIODevice::ReadOnly))
        throw AssetError("Cannot open character shader " + PathUtf8(path));
    const QByteArray source = file.readAll();
    const char *data = source.constData();
    const GLuint shader = gl.glCreateShader(stage);
    gl.glShaderSource(shader, 1, &data, nullptr);
    gl.glCompileShader(shader);
    GLint ok = 0;
    gl.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        GLint length = 0;
        gl.glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        QByteArray log(std::max(1, length), '\0');
        gl.glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
        gl.glDeleteShader(shader);
        throw AssetError("Cannot compile " + PathUtf8(path) + ": " + log.constData());
    }
    return shader;
}

GLuint program(GL &gl, const std::filesystem::path &path, const char *pass)
{
    const auto prefix = std::string(pass);
    const GLuint vertex = compileShader(gl, path / (prefix + "VS.glsl"), GL_VERTEX_SHADER);
    const auto releaseVertex = qScopeGuard([&] { gl.glDeleteShader(vertex); });
    const GLuint fragment = compileShader(gl, path / (prefix + "PS.glsl"), GL_FRAGMENT_SHADER);
    const auto releaseFragment = qScopeGuard([&] { gl.glDeleteShader(fragment); });
    const GLuint id = gl.glCreateProgram();
    gl.glAttachShader(id, vertex);
    gl.glAttachShader(id, fragment);
    gl.glLinkProgram(id);
    GLint ok = 0;
    gl.glGetProgramiv(id, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        GLint length = 0;
        gl.glGetProgramiv(id, GL_INFO_LOG_LENGTH, &length);
        QByteArray log(std::max(1, length), '\0');
        gl.glGetProgramInfoLog(id, log.size(), nullptr, log.data());
        gl.glDeleteProgram(id);
        throw AssetError("Cannot link " + prefix + ": " + log.constData());
    }
    return id;
}

void setCamera(CharacterLighting &light, const RigBridge &rig, QSize size, const Camera &camera)
{
    constexpr float units = RigBridge::HostUnitsPerMetre;
    constexpr float nearZ = .01f * units, farZ = 100 * units;
    if (!(camera.distance > 0) || !std::isfinite(camera.distance))
        throw AssetError("Expected a positive camera distance");
    const float yaw = camera.yaw * std::numbers::pi_v<float> / 180.f;
    const Vec3 eye{camera.pan + std::sin(yaw) * camera.distance, camera.height,
                   std::cos(yaw) * camera.distance};
    const Vec3 target{camera.pan, camera.height, 0};
    const Vec3 hostEye = rig.NativeToHost(eye);
    const Vec3 forward = Normalize(rig.NativeToHost(target) - hostEye);
    const Vec3 right = Normalize(Cross({0, 1, 0}, forward));
    const Vec3 up = Cross(forward, right);
    const std::array<Vec3, 3> axes{right, up, forward};
    Mat4 view;
    for (int i = 0; i < 3; ++i)
    {
        view.At(i, 0) = axes[i].x;
        view.At(i, 1) = axes[i].y;
        view.At(i, 2) = axes[i].z;
        view.At(i, 3) = -Dot(axes[i], hostEye);
    }
    light.fieldOfView = 25;
    const float scale = 1.f / std::tan(light.fieldOfView * std::numbers::pi_v<float> / 360.f);
    Mat4 projection;
    projection.v.fill(0);
    projection.At(0, 0) = scale * float(size.height()) / float(size.width());
    projection.At(1, 1) = scale;
    projection.At(2, 2) = farZ / (farZ - nearZ);
    projection.At(2, 3) = -nearZ * projection.At(2, 2);
    projection.At(3, 2) = 1;
    light.viewProjection = projection * view * rig.HostTransform();
    light.cameraPosition = eye;
    light.cameraViewZ = Normalize(eye - target);
    light.orthographic = false;
    light.fogProjection = {nearZ, farZ, 1 / units, 0};
    light.screenParams = {float(size.width()), float(size.height()), 1, 0};
}

void applyPass(GL &gl, const MaterialPass &pass)
{
    static constexpr GLenum compare[]{GL_ALWAYS, GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL,
                                      GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    static constexpr GLenum stencilOp[]{GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR,
                                        GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
    static constexpr GLenum blend[]{GL_ZERO, GL_ONE, GL_DST_COLOR, GL_SRC_COLOR,
                                    GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_COLOR,
                                    GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_SRC_ALPHA_SATURATE,
                                    GL_ONE_MINUS_SRC_ALPHA};
    if (pass.cull == CullMode::Off)
        gl.glDisable(GL_CULL_FACE);
    else
    {
        gl.glEnable(GL_CULL_FACE);
        gl.glCullFace(pass.cull == CullMode::Front ? GL_FRONT : GL_BACK);
    }
    gl.glDepthMask(pass.depthWrite);
    gl.glDepthFunc(compare[size_t(pass.depthTest)]);
    if (pass.stencil.enabled)
    {
        const auto &s = pass.stencil;
        gl.glEnable(GL_STENCIL_TEST);
        gl.glStencilMask(s.writeMask);
        gl.glStencilFunc(compare[size_t(s.compare)], s.reference, s.readMask);
        gl.glStencilOp(stencilOp[size_t(s.fail)], stencilOp[size_t(s.depthFail)], stencilOp[size_t(s.pass)]);
    }
    else gl.glDisable(GL_STENCIL_TEST);
    // Material alpha blends color. The velocity attachment keeps the visible surface's vector.
    if (pass.sourceColor == BlendFactor::One && pass.destinationColor == BlendFactor::Zero &&
        pass.sourceAlpha == BlendFactor::One && pass.destinationAlpha == BlendFactor::Zero)
        gl.glDisablei(GL_BLEND, 0);
    else
    {
        gl.glEnablei(GL_BLEND, 0);
        gl.glBlendFuncSeparate(blend[size_t(pass.sourceColor)], blend[size_t(pass.destinationColor)],
                               blend[size_t(pass.sourceAlpha)], blend[size_t(pass.destinationAlpha)]);
    }
}

void configureAttributes(GL &gl)
{
    static constexpr size_t offsets[]{offsetof(Vertex, position), offsetof(Vertex, normal),
        offsetof(Vertex, tangent), offsetof(Vertex, color), offsetof(Vertex, uv),
        offsetof(Vertex, uv) + sizeof(Vec2), offsetof(Vertex, uv) + 2 * sizeof(Vec2)};
    static constexpr GLint sizes[]{3, 3, 4, 4, 2, 2, 2};
    for (GLuint i = 0; i < std::size(offsets); ++i)
    {
        gl.glEnableVertexAttribArray(i);
        gl.glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, sizeof(Vertex),
                                 reinterpret_cast<const void *>(offsets[i]));
    }
}

void uploadImage(GL &gl, const Texture &source, GLint limit)
{
    // The recovered preview runs in gamma space. Top-down source bytes plus
    // exported UVs reproduce the D3D texture addressing for each mip.
    const auto upload = [&](int mip, unsigned width, unsigned height, const unsigned char *pixels) {
        if (!width || !height || width > unsigned(limit) || height > unsigned(limit))
            throw AssetError("Invalid character texture dimensions");
        gl.glTexImage2D(GL_TEXTURE_2D, mip, GL_RGBA8, GLsizei(width), GLsizei(height),
                        0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto uploadScaled = [&](QImage image) {
        if (image.width() > limit || image.height() > limit)
            image = image.scaled(limit, limit, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (image.isNull()) throw AssetError("Cannot allocate RGBA texture");
        upload(0, image.width(), image.height(), image.constBits());
        gl.glGenerateMipmap(GL_TEXTURE_2D);
    };
    if (!source.decodedLevels.empty())
    {
        size_t first = 0;
        while (first + 1 < source.decodedLevels.size() &&
               (source.decodedLevels[first].width > unsigned(limit) || source.decodedLevels[first].height > unsigned(limit))) ++first;
        unsigned width = source.decodedLevels.front().width, height = source.decodedLevels.front().height;
        for (size_t i = 0; i < source.decodedLevels.size(); ++i)
        {
            const auto &mip = source.decodedLevels[i];
            if (mip.width != width || mip.height != height || mip.rgba.size() != size_t(width) * height * 4)
                throw AssetError("Invalid character texture mip chain");
            if (i >= first)
            {
                if (width > unsigned(limit) || height > unsigned(limit))
                    uploadScaled(QImage(mip.rgba.data(), int(width), int(height), int(width)*4, QImage::Format_RGBA8888));
                else upload(int(i-first), width, height, mip.rgba.data());
            }
            width = std::max(1u, width / 2);
            height = std::max(1u, height / 2);
        }
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(source.decodedLevels.size() - first - 1));
    }
    else
    {
        QImage image;
        const bool decoded = source.path.empty()
            ? image.loadFromData(QByteArrayView(source.encoded))
            : image.load(filename(source.path));
        if (!decoded)
        {
            std::vector<std::uint8_t> pixels;
            unsigned w=0, h=0;
            if (source.path.empty() || !MotionTraceEditor::PreviewTextureFileLoader::LoadTgaPixels(source.path,pixels,w,h))
                throw AssetError("Cannot decode character texture " + PathUtf8(source.path));
            image=QImage(pixels.data(),int(w),int(h),int(w*4),QImage::Format_RGBA8888).copy();
        }
        image = image.convertToFormat(QImage::Format_RGBA8888);
        uploadScaled(image);
    }
    const auto wrap = [](int mode) {
        return mode == GL_CLAMP_TO_EDGE || mode == GL_MIRRORED_REPEAT ? mode : int(GL_REPEAT);
    };
    int minFilter = source.minFilter;
    if (minFilter != GL_NEAREST && minFilter != GL_LINEAR &&
        (minFilter < GL_NEAREST_MIPMAP_NEAREST || minFilter > GL_LINEAR_MIPMAP_LINEAR))
        minFilter = GL_LINEAR_MIPMAP_LINEAR;
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap(source.wrapU));
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap(source.wrapV));
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, source.magFilter == GL_NEAREST ? GL_NEAREST : GL_LINEAR);
    checkGL(gl, "Upload character texture");
}
} // namespace

struct QtRenderer::Impl
{
    QOffscreenSurface surface;
    QOpenGLContext context;
    GL *gl = nullptr;
    GLuint mmdProgram=0, shadowProgram=0, shadowBuffer=0, shadowMap=0, sharedToon=0;
    GLuint resolveBuffer=0, resolveColor=0;
    bool selfShadow=true, blur=false, allocatedBlur=false, history=false;
    QPointF frameOrigin,lastFrameOrigin;
    Mat4 previousMatrix;
    GLuint blurProgram=0, blurVao=0, velocityBuffer=0, blurInput=0;
    std::array<GLuint,2> blurTextures{};

    int requestedSamples=1, allocatedSamples=0, maxSamples=1;
    static constexpr int shadowResolution=1024;
    std::array<GLuint, 4> fallbacks{};
    GLuint framebuffer{}, colorBuffer{}, depthStencil{};
    QSize framebufferSize;
    GLint textureLimit{}, targetLimit{};
    int requestedTextureLimit = 0;
    float outlineScale = 1.f;

    struct Mesh
    {
        GLuint vao{}, vertex{}, index{}, material{};
        GLuint priorBuffer{};
        std::vector<Vec3> previous;
        GLsizei count{};
    };
    struct Image
    {
        GLuint id{};
        std::filesystem::path path;
        std::array<int, 4> sampling{};
        int limit = 0;
    };
    std::shared_ptr<const Model> model;
    std::vector<Mesh> meshes;
    std::vector<Image> images;

    explicit Impl(const std::filesystem::path &shaderDirectory)
    {
        QSurfaceFormat format;
        format.setRenderableType(QSurfaceFormat::OpenGL);
        format.setVersion(4, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        context.setFormat(format);
        if (!context.create() || context.isOpenGLES() || context.format().version() < std::pair(4, 3))
            throw AssetError("Desktop OpenGL 4.3 is required for the character renderer");
        surface.setFormat(context.format());
        surface.create();
        if (!surface.isValid()) throw AssetError("Cannot create an offscreen character rendering surface");
        const auto finish = activate(context, surface);
        gl = context.extraFunctions();
        gl->initializeOpenGLFunctions();
        if (auto *app=QCoreApplication::instance())
            app->setProperty("perchGraphicsDevice",QString::fromLatin1(reinterpret_cast<const char*>(gl->glGetString(GL_RENDERER))));
        gl->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &textureLimit);
        gl->glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &targetLimit);
        gl->glGetIntegerv(GL_MAX_SAMPLES,&maxSamples);
        gl->glGenFramebuffers(1,&resolveBuffer);gl->glGenRenderbuffers(1,&resolveColor);
        shadowProgram=program(*gl,shaderDirectory,"Shadow");
        blurProgram=program(*gl,shaderDirectory,"Blur");
        gl->glGenVertexArrays(1,&blurVao);gl->glGenRenderbuffers(1,&velocityBuffer);
        gl->glGenFramebuffers(1,&blurInput);gl->glGenTextures(2,blurTextures.data());
        mmdProgram=program(*gl,shaderDirectory,"Mmd");
        gl->glGenFramebuffers(1, &framebuffer);
        gl->glGenRenderbuffers(1, &colorBuffer);
        gl->glGenRenderbuffers(1, &depthStencil);
        static constexpr unsigned char pixels[][4] = {
            {255,255,255,255}, {0,0,0,255}, {128,128,128,255}, {0,0,128,255}};
        gl->glGenTextures(GLsizei(fallbacks.size()), fallbacks.data());
        for (size_t i = 0; i < fallbacks.size(); ++i)
        {
            gl->glBindTexture(GL_TEXTURE_2D, fallbacks[i]);
            gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels[i]);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        }
        gl->glEnable(GL_DEPTH_TEST);
        gl->glDisable(GL_DITHER);
        gl->glFrontFace(GL_CW);
        checkGL(*gl, "Initialize character renderer");
    }

    GLuint commonToon()
    {
        if (sharedToon) return sharedToon;
        std::array<unsigned char, 32 * 4> pixels{};
        for (int y=0;y<32;++y) {
            const auto gray=static_cast<unsigned char>(y<15?255:205);
            pixels[size_t(y)*4]=pixels[size_t(y)*4+1]=pixels[size_t(y)*4+2]=gray;
            pixels[size_t(y)*4+3]=255;
        }
        gl->glGenTextures(1,&sharedToon);gl->glBindTexture(GL_TEXTURE_2D,sharedToon);
        gl->glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,32,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        gl->glGenerateMipmap(GL_TEXTURE_2D);
        checkGL(*gl,"Create shared toon ramp");
        return sharedToon;
    }

    // All GL names belong to the private context. Destruction of that context
    // releases the final model, programs and render targets together.
    void setModel(const std::shared_ptr<const Model> &next)
    {
        if (model == next) return;
        history=false;
        for (const auto &mesh : meshes)
        {
            gl->glDeleteVertexArrays(1, &mesh.vao);
            const GLuint buffers[]{mesh.vertex, mesh.index, mesh.material, mesh.priorBuffer};
            gl->glDeleteBuffers(4, buffers);
        }
        for (const auto &image : images) gl->glDeleteTextures(1, &image.id);
        images.clear();
        meshes.clear();
        model.reset();
        meshes.resize(next->primitives.size());
        for (size_t i = 0; i < meshes.size(); ++i)
        {
            auto &mesh = meshes[i];
            const auto &indices = next->primitives[i].indices;
            if (indices.size() > size_t(std::numeric_limits<GLsizei>::max()))
                throw AssetError("Too many indices in character mesh");
            mesh.count = GLsizei(indices.size());
            gl->glGenVertexArrays(1, &mesh.vao);
            gl->glBindVertexArray(mesh.vao);
            gl->glGenBuffers(1, &mesh.vertex);
            gl->glBindBuffer(GL_ARRAY_BUFFER, mesh.vertex);
            configureAttributes(*gl);
            gl->glGenBuffers(1, &mesh.index);
            gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.index);
            gl->glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(indices.size() * sizeof(unsigned)),
                             indices.data(), GL_STATIC_DRAW);
            gl->glGenBuffers(1, &mesh.material);
            gl->glGenBuffers(1, &mesh.priorBuffer);
        }
        checkGL(*gl, "Upload character mesh indices");
        model = next;
    }

    GLuint texture(const Scene &scene, const PackedTexture &slot)
    {
        if (slot.texture < 0) return fallbacks.at(size_t(slot.fallback));
        const size_t index = size_t(slot.texture);
        const auto &source = scene.textures.at(index);
        auto &image = images.at(index);
        // A recoloured scene can reuse the model and the same slot index for a
        // different exported PNG. Embedded images belong to the immutable model.
        const std::array sampling{source.wrapU, source.wrapV, source.minFilter, source.magFilter};
        const int limit = requestedTextureLimit ? std::min(requestedTextureLimit, textureLimit) : textureLimit;
        if (image.id && image.path == source.path && image.sampling == sampling && image.limit == limit) return image.id;
        if (image.id) gl->glDeleteTextures(1, &image.id);
        gl->glGenTextures(1, &image.id);
        gl->glBindTexture(GL_TEXTURE_2D, image.id);
        try
        {
            uploadImage(*gl, source, limit);
            image.limit = limit;
            image.path = source.path;
            image.sampling = sampling;
        }
        catch (...)
        {
            gl->glDeleteTextures(1, &image.id);
            image.id = 0;
            throw;
        }
        return image.id;
    }

    Mat4 drawShadowMap(const CharacterState &state, Vec3 sunlight)
    {
        if(!shadowBuffer)
        {
            gl->glGenFramebuffers(1,&shadowBuffer);gl->glGenTextures(1,&shadowMap);
            gl->glBindTexture(GL_TEXTURE_2D,shadowMap);
            gl->glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT24,shadowResolution,shadowResolution,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,nullptr);
            gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_REF_TO_TEXTURE);
            gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_FUNC,GL_LEQUAL);
        }
        gl->glBindFramebuffer(GL_FRAMEBUFFER,shadowBuffer);
        gl->glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,shadowMap,0);
        const GLenum none=GL_NONE;
        gl->glDrawBuffers(1,&none);gl->glReadBuffer(GL_NONE);
        if(gl->glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw AssetError("Cannot create PMX shadow map");
        const Vec3 forward=Normalize(sunlight)*-1.f;
        const Vec3 right=Normalize(Cross(std::abs(forward.y)>.96f?Vec3{1,0,0}:Vec3{0,1,0},forward));
        const std::array<Vec3,3> axes{right,Cross(forward,right),forward};
        Mat4 projection;
        for(int row=0;row<3;++row)
        {
            float low=1e30f, high=-low;
            for(unsigned k=0;k<8;++k){
                const auto p=state.rig.HostToNative({k&1?state.bounds.hi.x:state.bounds.lo.x,
                    k&2?state.bounds.hi.y:state.bounds.lo.y,k&4?state.bounds.hi.z:state.bounds.lo.z});
                float coordinate=Dot(p,axes[row]);low=std::min(low,coordinate);high=std::max(high,coordinate);
            }
            const float span=high-low+.04f;
            projection.At(row,0)=2*axes[row].x/span;projection.At(row,1)=2*axes[row].y/span;
            projection.At(row,2)=2*axes[row].z/span;projection.At(row,3)=-(high+low)/span;
        }
        gl->glUseProgram(shadowProgram);
        gl->glUniformMatrix4fv(gl->glGetUniformLocation(shadowProgram,"lightVP"),1,GL_FALSE,projection.v.data());
        gl->glViewport(0,0,shadowResolution,shadowResolution);
        gl->glDisable(GL_STENCIL_TEST);gl->glDisable(GL_BLEND);gl->glDisable(GL_CULL_FACE);
        gl->glEnable(GL_DEPTH_TEST);gl->glDepthMask(GL_TRUE);gl->glDepthFunc(GL_LESS);
        gl->glClear(GL_DEPTH_BUFFER_BIT);
        gl->glEnable(GL_POLYGON_OFFSET_FILL);gl->glPolygonOffset(1.2f,2.f);
        for(size_t i=0;i<meshes.size();++i) {
            const auto &mat=state.scene.materials[i];
            if(!mat.ints.at("castShadow") || mat.colors.at("diffuse").w<=.01f)continue;
            gl->glBindVertexArray(meshes[i].vao);
            gl->glDrawElements(GL_TRIANGLES,meshes[i].count,GL_UNSIGNED_INT,nullptr);
        }
        gl->glDisable(GL_POLYGON_OFFSET_FILL);gl->glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
        return projection;
    }

    void drawOriginal(const CharacterState &state, const CharacterLighting &light, QSize size, QSize requested)
    {
        const Scene &scene=state.scene;
        for(size_t i=0;i<meshes.size();++i) {
            const auto &geometry=scene.posedMeshes.at(i);
            auto &mesh=meshes[i];gl->glBindVertexArray(mesh.vao);
            if (allocatedBlur) {
                if(history && mesh.previous.size()==geometry.size()) {
                    gl->glBindBuffer(GL_ARRAY_BUFFER,mesh.priorBuffer);
                    gl->glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(mesh.previous.size()*sizeof(Vec3)),mesh.previous.data(),GL_STREAM_DRAW);
                    gl->glEnableVertexAttribArray(7);gl->glVertexAttribPointer(7,3,GL_FLOAT,GL_FALSE,sizeof(Vec3),nullptr);
                } else gl->glDisableVertexAttribArray(7);
                mesh.previous.resize(geometry.size());
                for(size_t v=0;v<geometry.size();++v)mesh.previous[v]=geometry[v].position;
            } else gl->glDisableVertexAttribArray(7);
            gl->glBindBuffer(GL_ARRAY_BUFFER,meshes[i].vertex);
            gl->glBufferData(GL_ARRAY_BUFFER,GLsizeiptr(geometry.size()*sizeof(Vertex)),geometry.data(),GL_STREAM_DRAW);
        }
        const Mat4 shadowProjection=selfShadow?drawShadowMap(state,light.direction):Mat4{};
        gl->glViewport(0,0,size.width(),size.height());
        gl->glUseProgram(mmdProgram);
        const auto loc=[&](const char *name){return gl->glGetUniformLocation(mmdProgram,name);};
        gl->glUniformMatrix4fv(loc("vp"),1,GL_FALSE,light.viewProjection.v.data());
        const QPointF delta=frameOrigin-lastFrameOrigin;
        const QPointF shift(delta.x()*size.width()/requested.width(), delta.y()*size.height()/requested.height());
        gl->glUniform2f(loc("frameDelta"),float(shift.x()),float(-shift.y()));
        gl->glUniform1i(loc("hasHistory"),allocatedBlur && history);
        gl->glUniformMatrix4fv(loc("previousVP"),1,GL_FALSE,previousMatrix.v.data());
        gl->glUniformMatrix4fv(loc("shadowVP"),1,GL_FALSE,shadowProjection.v.data());
        gl->glActiveTexture(GL_TEXTURE3);gl->glBindTexture(GL_TEXTURE_2D,shadowMap);
        gl->glUniform2f(loc("viewport"),float(size.width()),float(size.height()));
        gl->glUniform3f(loc("eye"),light.cameraPosition.x,light.cameraPosition.y,light.cameraPosition.z);
        gl->glUniform3f(loc("sunDirection"),light.direction.x,light.direction.y,light.direction.z);
        std::vector<size_t> order(meshes.size());
        for(size_t i=0;i<order.size();++i)order[i]=i;
        std::stable_partition(order.begin(),order.end(),[&](size_t i){return scene.materials[i].colors.at("diffuse").w>=.999f;});
        for(auto i:order)
        {
            const auto &m=scene.materials[i];
            const auto &mesh=meshes[i];
            MaterialPass pass;
            pass.depthWrite=m.colors.at("diffuse").w>=.999f;
            pass.cull=m.doubleSided?CullMode::Off:CullMode::Back;
            pass.sourceColor=BlendFactor::SourceAlpha;pass.destinationColor=BlendFactor::OneMinusSourceAlpha;
            pass.destinationAlpha=BlendFactor::OneMinusSourceAlpha;
            applyPass(*gl,pass);
            gl->glBindVertexArray(mesh.vao);
            gl->glUniform1i(loc("receiveShadow"),selfShadow && m.ints.at("receiveShadow"));
            for(const char *name:{"diffuse","ambient","specular","edge","textureMul","textureAdd","sphereMul","sphereAdd","toonMul","toonAdd"})
            {
                const auto c=m.colors.at(name);gl->glUniform4f(loc(name),c.x,c.y,c.z,c.w);
            }
            int flags[3]{};
            std::array<GLuint,3> handles{};
            const char *names[]={"base","sphere","toon"};
            for(int t=0;t<3;++t)
            {
                PackedTexture binding;
                if(auto it=m.textures.find(names[t]);it!=m.textures.end())
                { binding.texture=it->second.texture;flags[t]=t==1?m.ints.at("sphereMode"):1; }
                handles[size_t(t)]=texture(scene,binding);
            }
            if (!flags[2] && m.ints.contains("sharedToon") && m.ints.at("sharedToon"))
            {
                gl->glActiveTexture(GL_TEXTURE2);handles[2]=commonToon();flags[2]=1;
            }
            for(size_t t=0;t<handles.size();++t)
            {
                gl->glActiveTexture(GL_TEXTURE0+GLenum(t));gl->glBindTexture(GL_TEXTURE_2D,handles[t]);
            }
            gl->glActiveTexture(GL_TEXTURE3);gl->glBindTexture(GL_TEXTURE_2D,shadowMap);
            gl->glUniform3iv(loc("textures"),1,flags);gl->glUniform1f(loc("edgeWidth"),0);
            gl->glDrawElements(GL_TRIANGLES,mesh.count,GL_UNSIGNED_INT,nullptr);
            if(outlineScale>0 && m.floats.at("edgeWidth")>0)
            {
                pass.cull=CullMode::Front;applyPass(*gl,pass);
                gl->glUniform1f(loc("edgeWidth"),outlineScale*m.floats.at("edgeWidth"));
                gl->glDrawElements(GL_TRIANGLES,mesh.count,GL_UNSIGNED_INT,nullptr);
            }
        }
    }

    void targets(QSize size, bool wantsBlur)
    {
        const int samples=std::clamp(requestedSamples,1,maxSamples);
        gl->glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
        if(framebufferSize==size && allocatedSamples==samples && allocatedBlur==wantsBlur)return;
        history=false;
        auto attach=[&](GLuint buffer,GLenum format,GLenum attachment,int count) {
            gl->glBindRenderbuffer(GL_RENDERBUFFER,buffer);
            if(count>1)gl->glRenderbufferStorageMultisample(GL_RENDERBUFFER,count,format,size.width(),size.height());
            else gl->glRenderbufferStorage(GL_RENDERBUFFER,format,size.width(),size.height());
            gl->glFramebufferRenderbuffer(GL_FRAMEBUFFER,attachment,GL_RENDERBUFFER,buffer);
        };
        attach(colorBuffer,GL_RGBA8,GL_COLOR_ATTACHMENT0,samples);
        attach(depthStencil,GL_DEPTH24_STENCIL8,GL_DEPTH_STENCIL_ATTACHMENT,samples);
        const GLenum buffers[]{GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1};
        if(wantsBlur) attach(velocityBuffer,GL_RG16F,GL_COLOR_ATTACHMENT1,samples);
        else gl->glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_RENDERBUFFER,0);
        gl->glDrawBuffers(wantsBlur ? 2 : 1,buffers);
        if(gl->glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw AssetError("Incomplete character framebuffer");
        if(samples>1 || wantsBlur){
            gl->glBindFramebuffer(GL_FRAMEBUFFER,resolveBuffer);
            attach(resolveColor,GL_RGBA8,GL_COLOR_ATTACHMENT0,1);
            if(gl->glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw AssetError("Incomplete resolved framebuffer");
            gl->glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
        }
        if(wantsBlur) {
            gl->glBindFramebuffer(GL_FRAMEBUFFER,blurInput);
            for(int i=0;i<2;++i){
                gl->glBindTexture(GL_TEXTURE_2D,blurTextures[i]);
                gl->glTexImage2D(GL_TEXTURE_2D,0,i?GL_RG16F:GL_RGBA8,size.width(),size.height(),0,i?GL_RG:GL_RGBA,i?GL_FLOAT:GL_UNSIGNED_BYTE,nullptr);
                gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
                gl->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
                gl->glFramebufferTexture2D(GL_FRAMEBUFFER,buffers[i],GL_TEXTURE_2D,blurTextures[i],0);
            }
            if(gl->glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw AssetError("Incomplete motion buffer");
            gl->glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
        }
        allocatedBlur=wantsBlur;
        framebufferSize=size;allocatedSamples=samples;
    }

    QImage render(const CharacterState &state, CharacterLighting light, QSize size, const Camera &camera)
    {
        if (size.isEmpty())
            throw AssetError("Invalid character frame dimensions");
        const auto requested = size;
        // Nominal desktop size can exceed the device target limits. Render a bounded
        // frame with the same aspect ratio; callers scale it to their logical geometry.
        const int edgeLimit = std::min({targetLimit, textureLimit, 4096});
        const double ratio = std::min({1., double(edgeLimit) / size.width(),
            double(edgeLimit) / size.height(),
            std::sqrt(double(4 * 1024 * 1024) / (double(size.width()) * size.height()))});
        if (ratio < 1.) size = QSize(std::max(1, int(size.width() * ratio)),
                                     std::max(1, int(size.height() * ratio)));
        const auto finish = activate(context, surface);
        const Scene &scene = state.scene;
        if (scene.model->primitives.empty()) throw AssetError("Character has no mesh primitives");
        setModel(scene.model);
        if (images.size() < scene.textures.size()) images.resize(scene.textures.size());

        setCamera(light, state.rig, size, camera);
        targets(size,blur);
        gl->glViewport(0, 0, size.width(), size.height());
        gl->glClearColor(0, 0, 0, 0);
        gl->glEnable(GL_DEPTH_TEST);
        gl->glDepthMask(GL_TRUE);
        gl->glStencilMask(255);
        gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        drawOriginal(state,light,size,requested);
        if(allocatedBlur){
            gl->glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffer);gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER,blurInput);
            for(unsigned i=0;i<2;++i){
                const GLenum attachment=GL_COLOR_ATTACHMENT0+i;
                gl->glReadBuffer(attachment);gl->glDrawBuffers(1,&attachment);
                gl->glBlitFramebuffer(0,0,size.width(),size.height(),0,0,size.width(),size.height(),GL_COLOR_BUFFER_BIT,GL_NEAREST);
            }
            gl->glReadBuffer(GL_COLOR_ATTACHMENT0);
            gl->glBindFramebuffer(GL_FRAMEBUFFER,resolveBuffer);
            gl->glDisable(GL_BLEND);gl->glDisable(GL_DEPTH_TEST);gl->glDisable(GL_STENCIL_TEST);gl->glDisable(GL_CULL_FACE);
            gl->glUseProgram(blurProgram);gl->glBindVertexArray(blurVao);
            gl->glUniform1f(gl->glGetUniformLocation(blurProgram,"longest"),std::max(8.f,size.height()*.06f));
            for(unsigned i=0;i<2;++i){gl->glActiveTexture(GL_TEXTURE0+i);gl->glBindTexture(GL_TEXTURE_2D,blurTextures[i]);}
            gl->glDrawArrays(GL_TRIANGLES,0,3);
            previousMatrix=light.viewProjection;lastFrameOrigin=frameOrigin;history=true;
        }
        else if(allocatedSamples>1){
            gl->glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffer);gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER,resolveBuffer);
            gl->glBlitFramebuffer(0,0,size.width(),size.height(),0,0,size.width(),size.height(),GL_COLOR_BUFFER_BIT,GL_NEAREST);
            gl->glBindFramebuffer(GL_READ_FRAMEBUFFER,resolveBuffer);
        }
        QImage image(size,state.original ? QImage::Format_RGBA8888_Premultiplied : QImage::Format_RGBA8888);
        if (image.isNull()) throw AssetError("Cannot allocate character frame");
        gl->glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE, image.bits());
        checkGL(*gl, "Read character frame");
        return std::move(image).mirrored(false,true).convertToFormat(QImage::Format_RGBA8888);
    }
};

QtRenderer::QtRenderer(const std::filesystem::path &shaderDirectory) : impl(std::make_unique<Impl>(shaderDirectory)) {}
QtRenderer::~QtRenderer() = default;
void QtRenderer::setMotionBlur(bool enabled) { impl->blur=enabled; }
void QtRenderer::setFrameOrigin(QPointF position) { impl->frameOrigin=position; }
void QtRenderer::setQuality(bool selfShadow, int samples)
{ impl->selfShadow=selfShadow;impl->requestedSamples=samples; }
void QtRenderer::setMaterialOptions(int maximumTextureSize, float outlineScale)
{
    impl->requestedTextureLimit = std::clamp(maximumTextureSize, 0, 16384);
    impl->outlineScale = std::clamp(outlineScale, 0.f, 10.f);
}
Camera QtRenderer::frameModel(const CharacterState &state, QSize size, float yaw)
{
    Camera view;
    view.yaw=yaw;
    const auto center=state.rig.HostToNative((state.bounds.lo+state.bounds.hi)*.5f);
    view.pan=center.x;view.height=center.y;
    const float angle=yaw*std::numbers::pi_v<float>/180;
    const Vec3 back{std::sin(angle),0,std::cos(angle)}, right{-back.z,0,back.x};
    const float tangent=std::tan(25.f*std::numbers::pi_v<float>/360);
    const float aspect=float(std::max(1,size.width()))/std::max(1,size.height());
    view.distance=.1f;
    for(unsigned k=0;k<8;++k) {
        const Vec3 corner=state.rig.HostToNative({k&1?state.bounds.hi.x:state.bounds.lo.x,
            k&2?state.bounds.hi.y:state.bounds.lo.y,k&4?state.bounds.hi.z:state.bounds.lo.z});
        const Vec3 offset=corner-Vec3{view.pan,view.height,0};
        const float halfHeight=std::max(std::abs(offset.y),std::abs(Dot(offset,right))/aspect);
        view.distance=std::max(view.distance,Dot(offset,back)+1.1f*halfHeight/tangent+.02f);
    }
    return view;
}
QPointF QtRenderer::projectPoint(const CharacterState &state, Vec3 nativePoint, QSize size, const Camera &camera)
{
    CharacterLighting light;
    setCamera(light, state.rig, size, camera);
    const auto clip = TransformPoint(light.viewProjection, nativePoint);
    return {(clip.x + 1) * size.width() * .5, (1 - clip.y) * size.height() * .5};
}
QImage QtRenderer::render(const CharacterState &state, CharacterLighting light, QSize size, const Camera &camera)
{
    return impl->render(state, light, size, camera);
}
} // namespace mmp::qtapp
