#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "capture.hpp"
#include "mikudancestudio/screen_vertex.hpp"
#include "mikudancestudio/mme_bridge.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {
namespace {

void DrawTexturedOverlay(IDirect3DDevice9* device, IDirect3DBaseTexture9* texture,
                         IDirect3DVertexBuffer9* vertices, UINT triangles) {
    if (!vertices || !triangles)
        return;
    device->SetTexture(0, texture);
    device->SetStreamSource(0, vertices, 0, sizeof(TexturedScreenVertex));
    device->SetFVF(kTexturedScreenVertexFvf);
    mme::DrawPrimitive(device, D3DPT_TRIANGLELIST, 0, triangles);
}

void DrawLineOverlay(IDirect3DDevice9* device, IDirect3DVertexBuffer9* vertices, UINT lines) {
    if (!vertices || !lines)
        return;
    device->SetTexture(0, nullptr);
    device->SetStreamSource(0, vertices, 0, sizeof(ColoredScreenVertex));
    device->SetFVF(kColoredScreenVertexFvf);
    mme::DrawPrimitive(device, D3DPT_LINELIST, 0, lines);
}

#ifdef MIKUDANCESTUDIO_DIAG
// Read back screen.bmp only after EndScene so the render target is complete.
void DumpAccessoryScreenTexture(MMDApp* app, IDirect3DDevice9* device) {
    char directory[MAX_PATH]{};
    const DWORD length =
        GetEnvironmentVariableA("MIKUDANCESTUDIO_SCREEN_TEXTURE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;

    char stableCapture[2]{};
    if (GetEnvironmentVariableA("MIKUDANCESTUDIO_AB_STABLE_CAPTURE", stableCapture,
                                sizeof(stableCapture)) == 1 &&
        stableCapture[0] == '1') {
        char gatePath[MAX_PATH]{};
        std::snprintf(gatePath, sizeof(gatePath), "%s\\vb.capture.ready", directory);
        const DWORD attributes = GetFileAttributesA(gatePath);
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            return;
    }

    static LONG dumped = 0;
    if (InterlockedCompareExchange(&dumped, 1, 0) != 0)
        return;

    IDirect3DTexture9* texture = app->CaptureTexture();
    if (texture == nullptr)
        return;

    D3DSURFACE_DESC description{};
    IDirect3DSurface9* source = nullptr;
    IDirect3DSurface9* system = nullptr;
    D3DLOCKED_RECT locked{};
    bool isLocked = false;
    if (FAILED(texture->GetLevelDesc(0, &description)) ||
        FAILED(texture->GetSurfaceLevel(0, &source)) || source == nullptr ||
        FAILED(device->CreateOffscreenPlainSurface(description.Width, description.Height,
                                                   description.Format, D3DPOOL_SYSTEMMEM, &system,
                                                   nullptr)) ||
        system == nullptr || FAILED(device->GetRenderTargetData(source, system)) ||
        FAILED(system->LockRect(&locked, nullptr, D3DLOCK_READONLY))) {
        if (system != nullptr)
            system->Release();
        if (source != nullptr)
            source->Release();
        return;
    }
    isLocked = true;

    CreateDirectoryA(directory, nullptr);
    char rawPath[MAX_PATH]{};
    char bitmapPath[MAX_PATH]{};
    char metaPath[MAX_PATH]{};
    std::snprintf(rawPath, sizeof(rawPath), "%s\\screen_texture.bgra", directory);
    std::snprintf(bitmapPath, sizeof(bitmapPath), "%s\\screen_texture.bmp", directory);
    std::snprintf(metaPath, sizeof(metaPath), "%s\\screen_texture.meta.json", directory);

    const DWORD rowBytes = description.Width * 4;
    FILE* stream = nullptr;
    if (fopen_s(&stream, rawPath, "wb") == 0 && stream != nullptr) {
        for (UINT y = 0; y < description.Height; ++y) {
            const auto* row = static_cast<const std::uint8_t*>(locked.pBits) + y * locked.Pitch;
            std::fwrite(row, 1, rowBytes, stream);
        }
        std::fclose(stream);
    }

    if (fopen_s(&stream, bitmapPath, "wb") == 0 && stream != nullptr) {
        const DWORD pixelBytes = rowBytes * description.Height;
        BITMAPFILEHEADER fileHeader{
            0x4D42,
            static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + pixelBytes), 0,
            0, static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER))};
        BITMAPINFOHEADER info{};
        info.biSize = sizeof(info);
        info.biWidth = static_cast<LONG>(description.Width);
        info.biHeight = static_cast<LONG>(description.Height);
        info.biPlanes = 1;
        info.biBitCount = 32;
        info.biCompression = BI_RGB;
        info.biSizeImage = pixelBytes;
        std::fwrite(&fileHeader, 1, sizeof(fileHeader), stream);
        std::fwrite(&info, 1, sizeof(info), stream);
        for (UINT y = description.Height; y-- > 0;) {
            const auto* row = static_cast<const std::uint8_t*>(locked.pBits) + y * locked.Pitch;
            std::fwrite(row, 1, rowBytes, stream);
        }
        std::fclose(stream);
    }

    if (fopen_s(&stream, metaPath, "wb") == 0 && stream != nullptr) {
        const int mode = static_cast<int>(app->CaptureMode());
        RECT capture = app->RecordingWindow() != nullptr
                           ? RECT{0, 0, app->RenderWidth(), app->RenderHeight()}
                           : app->ViewportRect();
        if (mode == 2) {
            const double width = static_cast<double>(capture.right - capture.left);
            const double height = static_cast<double>(capture.bottom - capture.top);
            const double targetWidth = height * 4.0 / 3.0;
            if (targetWidth < width) {
                const double center = static_cast<double>(capture.left + capture.right) * 0.5;
                capture.left = static_cast<LONG>(center - targetWidth * 0.5);
                capture.right = static_cast<LONG>(center + targetWidth * 0.5);
            } else {
                const double targetHeight = width * 3.0 / 4.0;
                const double center = static_cast<double>(capture.top + capture.bottom) * 0.5;
                capture.top = static_cast<LONG>(center - targetHeight * 0.5);
                capture.bottom = static_cast<LONG>(center + targetHeight * 0.5);
            }
        }
        std::fprintf(stream,
                     "{\"schema\":2,\"width\":%u,\"height\":%u,"
                     "\"format\":%u,\"pitch\":%d,\"mode\":%d,"
                     "\"source_rect\":[%ld,%ld,%ld,%ld]}\n",
                     description.Width, description.Height,
                     static_cast<unsigned>(description.Format), locked.Pitch, mode, capture.left,
                     capture.top, capture.right, capture.bottom);
        std::fclose(stream);
    }

    if (isLocked)
        system->UnlockRect();
    system->Release();
    source->Release();
}
#else
inline void DumpAccessoryScreenTexture(MMDApp*, IDirect3DDevice9*) {
}
#endif

void ComposeSelfShadow(MMDApp* app, D3DRenderer* renderer, IDirect3DDevice9* device) {
    if (app->SelfShadowCompositionEnabled() == 0 || app->SelfShadowMode() <= 0)
        return;
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    DrawTexturedOverlay(device, renderer->shadowMapTexture, app->LeftViewportVertices(), 2);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
}

void ComposeCallbackTexture(MMDApp* app, IDirect3DDevice9* device) {
    if (app->DepthTextureCompositionEnabled() == 0 || app->DepthDeviceEnabled() == 0 ||
        app->FrameStepPlayback() != 0)
        return;
    DepthTextureProvider callback = app->DepthTextureCallback();
    if (callback == nullptr)
        return;
    IDirect3DTexture9* texture = nullptr;
    callback(&texture);
    DrawTexturedOverlay(device, texture, app->RightViewportVertices(), 2);
}

bool BeginFrameScene(MMDApp* app, D3DRenderer* renderer) {
    auto* device = renderer->device;
    DWORD clearFlags = D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER;
    if (renderer->stencilAvailable != 0)
        clearFlags |= D3DCLEAR_STENCIL;
    const D3DCOLOR clearColor = ViewportClearColor(app);
    mme::ClearScene(app, device, clearFlags, clearColor, 1.0f, 0);

    app->state.renderPassCount = 1;
    return SUCCEEDED(mme::BeginScene(app, device));
}

void DrawScenePasses(MMDApp* app, const FrameTransforms& frame) {
    if (UseEffectModelRenderer(app))
        RenderShadowMap(app, frame);

    // A callback can request another pass and change the renderer between passes.
    while (app->state.renderPassCount > 0) {
        --app->state.renderPassCount;
        if (UseEffectModelRenderer(app))
            RenderModelsEffect(app, frame.world);
        else
            RenderModelsFixed(app, frame.world);
    }
}

void DrawEditorOverlays(MMDApp* app, D3DRenderer* renderer, const float* world) {
    auto* device = renderer->device;
    if (app->state.rigidBodyDisplayEnabled == 1 || app->FrameCopyOrPhysicsDialog() != 0) {
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetTexture(0, nullptr);
        device->SetRenderState(D3DRS_ZENABLE, FALSE);
        if (app->FrameCopyOrPhysicsDialog() != 0)
            DrawAccessoryDebug(app);
        else
            DrawPhysicsCollisionDebug(app->Physics());
        device->SetRenderState(D3DRS_ZENABLE, TRUE);
        device->SetRenderState(D3DRS_LIGHTING, TRUE);
    }

    if (app->CameraMode() == 0 && app->PlaybackActive() == 0 &&
        app->FrameCopyOrPhysicsDialog() == 0) {
        DrawBoneOperationAxis(app, app->SelectedModel(), world);
    }

    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);

    DrawTexturedOverlay(device, app->TextOverlayTexture(), app->OverlayVertices(),
                        app->TextOverlayPrimitiveCount());
    DrawLineOverlay(device, renderer->lineVertexBuffer, app->LineOverlayPrimitiveCount());
    DrawTexturedOverlay(device, app->OverlayTexture(), app->SpriteOverlayVertices(),
                        app->SpriteOverlayPrimitiveCount());
}

// ---- Camera PiP (表示 > カメラ小窓) -------------------------------------
// Second scene pass into a small viewport in the bottom-right corner,
// showing the camera-track view while the main viewport stays in
// model-edit view. Runs inside the same BeginScene/EndScene as the main
// pass (no extra Present), after the accessory screen texture update and
// editor overlays, so captures/AVI never contain it (also skipped while
// recording). Everything the pass mutates is snapshotted and restored:
// the camera fields are shared with the editing view, so sampling the
// camera track would otherwise destroy the edit view's rotation/distance.
//
// Limitations (prototype): skipped when MME effects are active, in camera
// mode, while camera tracking (follow) is on, in stereo, and during
// recording/dialog modes; background picture/AVI quads are not drawn in
// the PiP (they are screen-space quads sized for the main viewport and
// would only crop); light/self-shadow/gravity tracks are not sampled, so
// PiP lighting follows the current edit state; the scene is drawn twice,
// so frame cost roughly doubles while enabled.
void DrawCameraPip(MMDApp* app, D3DRenderer* renderer) {
    auto* device = renderer->device;
    if (!CameraPipEnabled() || app->CameraMode() != 0 ||
        app->state.followCameraEnabled != 0 || app->RecordingWindow() != nullptr ||
        app->FrameCopyOrPhysicsDialog() != 0 || app->state.accessoryEditDialogOpen != 0 ||
        renderer->stereoEnabled != 0 || mme::EffectsActive())
        return;

    D3DVIEWPORT9 mainViewport{};
    if (FAILED(device->GetViewport(&mainViewport)) || mainViewport.Width < 320 ||
        mainViewport.Height < 240)
        return;
    // Same aspect as the main viewport (= render aspect), so the existing
    // projection aspect stays correct for the PiP. Size 0 = fit the
    // full black-bar width (resolved in the placement switch below;
    // outside a black bar it falls back to 25%).
    const int sizePercent = CameraPipSizePercent();
    const bool fitBarWidth = sizePercent == 0;
    DWORD pipWidth = mainViewport.Width *
                     static_cast<DWORD>(fitBarWidth ? 25 : sizePercent) / 100;
    if (!fitBarWidth) {
        if (pipWidth < 160)
            pipWidth = 160;
        if (pipWidth > 960)
            pipWidth = 960;
    }
    DWORD pipHeight = pipWidth * mainViewport.Height / mainViewport.Width;
    constexpr DWORD kMargin = 12;
    constexpr DWORD kBorder = 2;
    if (!fitBarWidth && pipHeight + kMargin + kBorder * 2 >= mainViewport.Height)
        return;
    // Placement (オプション > カメラ小窓). Black-bar positions use the
    // letterbox area beside the aspect-fitted viewport; when the bar is
    // too narrow the PiP clamps inside the viewport edge instead.
    RECT client{};
    GetClientRect(app->MainWindow(), &client);
    const int viewLeft = static_cast<int>(mainViewport.X);
    const int viewTop = static_cast<int>(mainViewport.Y);
    const int viewRight = viewLeft + static_cast<int>(mainViewport.Width);
    const int viewBottom = viewTop + static_cast<int>(mainViewport.Height);
    int pipX = viewRight - static_cast<int>(kMargin) - static_cast<int>(pipWidth);
    int pipY = viewBottom - static_cast<int>(kMargin) - static_cast<int>(pipHeight);
    switch (CameraPipPosition()) {
    case 1: // 左下
        pipX = viewLeft + static_cast<int>(kMargin);
        break;
    case 2: // 右上
        pipY = viewTop + static_cast<int>(kMargin);
        break;
    case 3: // 左上
        pipX = viewLeft + static_cast<int>(kMargin);
        pipY = viewTop + static_cast<int>(kMargin);
        break;
    case 4: // 右黒帯・下
    case 5: // 左黒帯・下
    case 6: // 左黒帯・上
    case 7: // 左黒帯・中
    case 8: // 右黒帯・上
    case 9: { // 右黒帯・中
        const int pos = CameraPipPosition();
        const bool rightBar = pos == 4 || pos >= 8;
        const int barLeft = rightBar ? viewRight : client.left;
        const int barRight = rightBar ? client.right : viewLeft;
        const int barWidth = barRight - barLeft;
        if (barWidth >= 168) {
            if (fitBarWidth) {
                // Full black-bar width including the teal border;
                // height follows the render aspect.
                pipWidth = static_cast<DWORD>(barWidth) - kBorder * 2;
                pipHeight = pipWidth * mainViewport.Height / mainViewport.Width;
            } else if (static_cast<int>(pipWidth) > barWidth - 8) {
                pipWidth = static_cast<DWORD>(barWidth - 8);
                pipHeight = pipWidth * mainViewport.Height / mainViewport.Width;
            }
            pipX = barLeft + (barWidth - static_cast<int>(pipWidth)) / 2;
            if (pos == 6 || pos == 8) // 上
                pipY = viewTop + static_cast<int>(kMargin);
            else if (pos == 7 || pos == 9) // 中
                pipY = viewTop + (static_cast<int>(mainViewport.Height) -
                                  static_cast<int>(pipHeight)) / 2;
            else // 下
                pipY = viewBottom - static_cast<int>(kMargin) - static_cast<int>(pipHeight);
        } else if (!rightBar) {
            pipX = viewLeft + static_cast<int>(kMargin);
        }
        break;
    }
    default: // 右下
        break;
    }
    // A very wide bar (fit-width) can make the PiP taller than the
    // viewport; scale it down to fit the height instead of dropping it.
    if (pipHeight + kBorder * 2 > mainViewport.Height) {
        pipHeight = mainViewport.Height - kBorder * 2;
        pipWidth = pipHeight * mainViewport.Width / mainViewport.Height;
        pipY = viewTop + static_cast<int>(kBorder);
        if (CameraPipPosition() >= 4) {
            const bool rightBar = CameraPipPosition() == 4 || CameraPipPosition() >= 8;
            const int barLeft = rightBar ? viewRight : client.left;
            const int barRight = rightBar ? client.right : viewLeft;
            pipX = barLeft + (barRight - barLeft - static_cast<int>(pipWidth)) / 2;
        }
    }
    if (pipX < static_cast<int>(kBorder))
        pipX = static_cast<int>(kBorder);
    if (pipY < viewTop + static_cast<int>(kBorder))
        pipY = viewTop + static_cast<int>(kBorder);
    D3DVIEWPORT9 pipViewport{};
    pipViewport.X = static_cast<DWORD>(pipX);
    pipViewport.Y = static_cast<DWORD>(pipY);
    pipViewport.Width = pipWidth;
    pipViewport.Height = pipHeight;
    pipViewport.MinZ = 0.0f;
    pipViewport.MaxZ = 1.0f;

    // Snapshot app state the camera sampling + scene pass can mutate.
    struct Snapshot {
        float cameraPosition[3];
        float pitch, yaw, roll, distance, fov, viewOffsetX, viewOffsetY;
        std::uint8_t perspective, cameraMode, pictureBackground;
        std::uint32_t aviBackground;
        std::int32_t parentModel, parentBone, renderPassCount;
        D3DMATRIX attachmentBasis, viewRotation, worldViewProjection, lightViewProjection;
        D3DLIGHT9 sceneLight;
        AccessoryRenderPass activePass;
        void* activeObject;
    } saved{};
    std::memcpy(saved.cameraPosition, app->CameraPosition(), sizeof(saved.cameraPosition));
    saved.pitch = app->CameraPitch();
    saved.yaw = app->CameraYaw();
    saved.roll = app->CameraRoll();
    saved.distance = app->CameraDistance();
    saved.fov = app->CameraFov();
    saved.viewOffsetX = app->ViewOffsetX();
    saved.viewOffsetY = app->ViewOffsetY();
    saved.perspective = app->CameraPerspective();
    saved.cameraMode = app->CameraMode();
    saved.pictureBackground = app->PictureBackgroundEnabled();
    saved.aviBackground = app->AviBackgroundEnabled();
    saved.parentModel = app->CameraParentModel();
    saved.parentBone = app->CameraParentBone();
    saved.renderPassCount = app->state.renderPassCount;
    saved.attachmentBasis = app->CameraAttachmentBasis();
    saved.viewRotation = app->ViewRotationTransform();
    saved.worldViewProjection = app->WorldViewProjection();
    saved.lightViewProjection = app->LightViewProjection();
    saved.sceneLight = app->SceneLight();
    saved.activePass = app->ActiveRenderPass();
    saved.activeObject = app->ActiveRenderObject();

    D3DMATRIX savedWorld{}, savedView{}, savedProjection{};
    device->GetTransform(D3DTS_WORLD, &savedWorld);
    device->GetTransform(D3DTS_VIEW, &savedView);
    device->GetTransform(D3DTS_PROJECTION, &savedProjection);
    static constexpr D3DRENDERSTATETYPE kSavedStates[] = {
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND,     D3DRS_DESTBLEND,  D3DRS_ZENABLE,
        D3DRS_ZFUNC,            D3DRS_LIGHTING,     D3DRS_CULLMODE,   D3DRS_FILLMODE,
        D3DRS_ALPHATESTENABLE,  D3DRS_STENCILENABLE, D3DRS_NORMALIZENORMALS,
    };
    DWORD savedStates[(sizeof(kSavedStates) / sizeof(kSavedStates[0]))] = {};
    for (std::size_t i = 0; i < (sizeof(kSavedStates) / sizeof(kSavedStates[0])); ++i)
        device->GetRenderState(kSavedStates[i], &savedStates[i]);

    const D3DCOLOR clearColor = ViewportClearColor(app);
    DWORD clearFlags = D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER;
    if (renderer->stencilAvailable != 0)
        clearFlags |= D3DCLEAR_STENCIL;

    // Black-bar PiP presents the full client width (see PresentFrame), so
    // clear both letterbox bars first to avoid stale backbuffer showing.
    if (CameraPipPosition() >= 4) {
        const D3DVIEWPORT9 bars[] = {
            {0, mainViewport.Y, mainViewport.X, mainViewport.Height, 0.0f, 1.0f},
            {static_cast<DWORD>(viewRight), mainViewport.Y,
             static_cast<DWORD>(std::max(0, static_cast<int>(client.right) - viewRight)),
             mainViewport.Height, 0.0f, 1.0f},
        };
        for (const auto& bar : bars) {
            if (bar.Width == 0)
                continue;
            device->SetViewport(&bar);
            device->Clear(0, nullptr, clearFlags, 0xFF1E1E20u, 1.0f, 0);
        }
    }
    // Border: clear a slightly larger rect, then the PiP rect inside it.
    D3DVIEWPORT9 borderViewport = pipViewport;
    borderViewport.X -= kBorder;
    borderViewport.Y -= kBorder;
    borderViewport.Width += kBorder * 2;
    borderViewport.Height += kBorder * 2;
    device->SetViewport(&borderViewport);
    device->Clear(0, nullptr, clearFlags, 0xFF14B8A6u, 1.0f, 0);
    device->SetViewport(&pipViewport);
    device->Clear(0, nullptr, clearFlags, clearColor, 1.0f, 0);

    app->CameraMode() = 1;
    app->PictureBackgroundEnabled() = 0;
    app->AviBackgroundEnabled() = 0;
    SampleCameraTrackAtCurrentFrame(app);
    const auto pipFrame = SetupFrameWorldTransform(app);
    app->state.renderPassCount = 1;
    DrawScenePasses(app, pipFrame);
    // ComposeSelfShadow is a screen-space quad sized for the main
    // viewport; the effect pass already shades with the shadow map.

    // Restore app state.
    std::memcpy(app->CameraPosition(), saved.cameraPosition, sizeof(saved.cameraPosition));
    app->CameraPitch() = saved.pitch;
    app->CameraYaw() = saved.yaw;
    app->CameraRoll() = saved.roll;
    app->CameraDistance() = saved.distance;
    app->CameraFov() = saved.fov;
    app->ViewOffsetX() = saved.viewOffsetX;
    app->ViewOffsetY() = saved.viewOffsetY;
    app->CameraPerspective() = saved.perspective;
    app->CameraMode() = saved.cameraMode;
    app->PictureBackgroundEnabled() = saved.pictureBackground;
    app->AviBackgroundEnabled() = saved.aviBackground;
    app->CameraParentModel() = saved.parentModel;
    app->CameraParentBone() = saved.parentBone;
    app->state.renderPassCount = saved.renderPassCount;
    app->CameraAttachmentBasis() = saved.attachmentBasis;
    app->ViewRotationTransform() = saved.viewRotation;
    app->WorldViewProjection() = saved.worldViewProjection;
    app->LightViewProjection() = saved.lightViewProjection;
    app->SceneLight() = saved.sceneLight;
    app->ActiveRenderPass() = saved.activePass;
    app->ActiveRenderObject() = saved.activeObject;

    // Restore device state for the next frame / Present.
    device->SetViewport(&mainViewport);
    device->SetTransform(D3DTS_WORLD, &savedWorld);
    device->SetTransform(D3DTS_VIEW, &savedView);
    device->SetTransform(D3DTS_PROJECTION, &savedProjection);
    device->SetLight(0, &app->SceneLight());
    for (std::size_t i = 0; i < (sizeof(kSavedStates) / sizeof(kSavedStates[0])); ++i)
        device->SetRenderState(kSavedStates[i], savedStates[i]);
    device->SetTexture(0, nullptr);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
}

// Camera-mode indicator: safe-frame rectangle + centre crosshair, so
// camera mode is obvious at a glance. Editor-only (never recorded).
void DrawSafeFrame(MMDApp* app, D3DRenderer* renderer) {
    auto* device = renderer->device;
    if (!app->CameraMode() || !SafeFrameEnabled() ||
        app->RecordingWindow() != nullptr || mme::EffectsActive())
        return;
    D3DVIEWPORT9 view{};
    if (FAILED(device->GetViewport(&view)) || view.Width < 64 || view.Height < 64)
        return;
    const float percent = static_cast<float>(SafeFramePercent()) / 100.0f;
    const float w = view.Width * percent;
    const float h = view.Height * percent;
    const float left = view.X + (view.Width - w) / 2.0f;
    const float top = view.Y + (view.Height - h) / 2.0f;
    const float right = left + w;
    const float bottom = top + h;
    const float cx = view.X + view.Width / 2.0f;
    const float cy = view.Y + view.Height / 2.0f;
    const float arm = CrosshairSizePx() / 2.0f;
    constexpr D3DCOLOR kTeal = 0xFF2DD4BFu;
    const ColoredScreenVertex vertices[] = {
        {left, top, 0.0f, 1.0f, kTeal},    {right, top, 0.0f, 1.0f, kTeal},
        {right, top, 0.0f, 1.0f, kTeal},   {right, bottom, 0.0f, 1.0f, kTeal},
        {right, bottom, 0.0f, 1.0f, kTeal}, {left, bottom, 0.0f, 1.0f, kTeal},
        {left, bottom, 0.0f, 1.0f, kTeal}, {left, top, 0.0f, 1.0f, kTeal},
        {cx - arm, cy, 0.0f, 1.0f, kTeal}, {cx + arm, cy, 0.0f, 1.0f, kTeal},
        {cx, cy - arm, 0.0f, 1.0f, kTeal}, {cx, cy + arm, 0.0f, 1.0f, kTeal},
    };
    device->SetTexture(0, nullptr);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetFVF(kColoredScreenVertexFvf);
    device->DrawPrimitiveUP(D3DPT_LINELIST, 6, vertices, sizeof(ColoredScreenVertex));
    device->SetRenderState(D3DRS_ZENABLE, TRUE);
}

} // namespace

bool RenderFrameScene(MMDApp* app) {
    auto* renderer = app->Renderer();
    if (!renderer || !renderer->device)
        return false;

    const auto frame = SetupFrameWorldTransform(app);
    UpdateFrameStereo(app);
    PrepareFrameSpriteOverlay(app);
    if (!app->MessageSeen())
        return false;

    const float* world = &frame.world._11;
    if (!app->state.accessoryEditDialogOpen) {
        for (int slot = 0; slot < kModelSlotCount; ++slot)
            if (auto* model = app->ModelSlot(slot))
                UpdateModelVertexBuffers(app, model, world);
    }

    if (!BeginFrameScene(app, renderer))
        return false;
    auto* device = renderer->device;
    DrawScenePasses(app, frame);
    ComposeSelfShadow(app, renderer, device);
    ComposeCallbackTexture(app, device);

    const bool capturing = app->RecordingWindow() != nullptr;
    const bool frameReady = !capturing || renderer->multisampleAvailable || capture::Downsample(*app);
    if (frameReady)
        capture::UpdateAccessoryTexture(*app);
    if (!capturing)
        DrawEditorOverlays(app, renderer, world);
    if (!capturing)
        DrawCameraPip(app, renderer);
    if (!capturing)
        DrawSafeFrame(app, renderer);

    const HRESULT hr = mme::EndScene(app, device);
    DumpAccessoryScreenTexture(app, device);
    return frameReady && SUCCEEDED(hr);
}

} // namespace mikudancestudio
