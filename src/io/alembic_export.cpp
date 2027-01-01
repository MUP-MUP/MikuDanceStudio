// Alembic (.abc, Ogawa) export of deformed model meshes for Blender.
//
// Structure: one OXform per model containing one OPolyMesh per material
// (material_NN_<name>, compact remapped vertices, constant topology),
// face-varying UVs and vertex colors (material diffuse), vertex normals.
// Models only; no
// camera or accessories. Coordinates are converted from MMD left-handed
// Y-up to Alembic right-handed Y-up: (x, y, -z), reversed winding,
// UV v flipped. Scale is raw MMD units times a user factor (default 1).
// Time sampling is uniform 30 fps starting at the export start frame.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <Alembic/Abc/All.h>
#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../physics/physics_step.hpp"
#include "../window/file_dialog.hpp"
#include "mikudancestudio/globals.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void InitializeSceneTracks(MMDApp& app);

namespace {

using namespace Alembic::Abc;
using namespace Alembic::AbcGeom;

std::string WideToUtf8(const wchar_t* text) {
    if (!text || !*text)
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1)
        return {};
    std::string out(static_cast<std::size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

std::string SjisToUtf8(const char* text, std::size_t capacity) {
    wchar_t wide[128]{};
    const int length = MultiByteToWideChar(932, 0, text, static_cast<int>(capacity), wide,
                                           static_cast<int>(_countof(wide) - 1));
    if (length <= 0)
        return {};
    wide[length] = L'\0';
    // The fixed-size field may not be NUL terminated; cut at first NUL.
    return WideToUtf8(wide);
}

std::string SanitizeName(std::string name, const std::string& fallback) {
    for (char& c : name) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|' || static_cast<unsigned char>(c) < 0x20)
            c = '_';
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
        name.pop_back();
    return name.empty() ? fallback : name;
}

std::string ModelName(const mdl::ModelRecord& model, int slot) {
    std::string name;
    if (model.pmxTextBuffers[0])
        name = WideToUtf8(model.pmxTextBuffers[0]);
    if (name.empty())
        name = SjisToUtf8(model.name, sizeof(model.name));
    char fallback[32];
    std::snprintf(fallback, sizeof(fallback), "model_%02d", slot);
    return SanitizeName(name, fallback);
}

struct ExportPart {
    OPolyMesh mesh;
    OV2fGeomParam uvs;
    ON3fGeomParam normals;
    OC3fGeomParam colors;
    std::vector<std::uint32_t> vertexMap; // compact index -> model vertex
    std::vector<std::int32_t> faceCounts;
    std::vector<std::int32_t> faceIndices;
    std::vector<std::uint32_t> uvIndices;
    std::vector<std::uint32_t> colorIndices;
    Imath::C3f color{1.0f, 1.0f, 1.0f};
};

struct AttrOptions {
    bool uv = true;
    bool normals = true;
    bool colors = true;
};

struct ExportModel {
    mdl::ModelRecord* model = nullptr;
    std::vector<ExportPart> parts;
};

std::string MaterialObjectName(const mdl::ModelRecord& model, std::uint32_t index) {
    char prefix[32];
    std::snprintf(prefix, sizeof(prefix), "material_%02u", index);
    wchar_t wide[256]{};
    if (ModelMaterialName(&model, index, wide, _countof(wide))) {
        const std::string name = SanitizeName(WideToUtf8(wide), "");
        if (!name.empty())
            return std::string(prefix) + "_" + name;
    }
    return prefix;
}

bool BuildModel(ExportModel& out, OObject parent, const TimeSamplingPtr& timeSampling, int slot,
                std::vector<std::string>& usedNames, const AttrOptions& attrs) {
    auto* model = out.model;
    std::string name = ModelName(*model, slot);
    std::string unique = name;
    for (int suffix = 2;; ++suffix) {
        bool taken = false;
        for (const auto& used : usedNames)
            taken = taken || used == unique;
        if (!taken)
            break;
        unique = name + "_" + std::to_string(suffix);
    }
    usedNames.push_back(unique);

    OXform xform(parent, unique, timeSampling);
    const std::uint32_t indexCount = model->indexCount;

    // One mesh object per material range, with compact remapped vertices.
    std::uint32_t offset = 0;
    for (std::uint32_t m = 0;; ++m) {
        std::uint32_t end = indexCount;
        Imath::C3f color(1.0f, 1.0f, 1.0f);
        if (m < model->materialCount) {
            const auto& material = model->materials[m];
            const std::uint32_t count =
                material.faceVertexCount > 0
                    ? static_cast<std::uint32_t>(material.faceVertexCount)
                    : 0;
            end = offset + count <= indexCount ? offset + count : indexCount;
            color = {material.diffuse[0], material.diffuse[1], material.diffuse[2]};
        }
        if (end > offset) {
            ExportPart part;
            part.color = color;
            const std::string partName = MaterialObjectName(*model, m);
            // Part object: an Xform named material_NN_<name> under the model
            // null, holding the mesh of the same name, so Blender's object
            // path reads /<model>/material_NN_<name>.
            OXform partXform(xform, partName, timeSampling);
            part.mesh = OPolyMesh(partXform, partName, timeSampling);
            auto schema = part.mesh.getSchema();
            if (attrs.uv)
                part.uvs = OV2fGeomParam(schema, "uv", true, kFacevaryingScope, 1, timeSampling);
            if (attrs.normals)
                part.normals = ON3fGeomParam(schema, "N", false, kVertexScope, 1, timeSampling);
            if (attrs.colors)
                part.colors = OC3fGeomParam(schema, "color", true, kFacevaryingScope, 1, timeSampling);

            std::vector<std::int32_t> remap(model->vertexCount, -1);
            const std::uint32_t partIndices = end - offset;
            part.faceCounts.assign(partIndices / 3, 3);
            part.faceIndices.resize(partIndices);
            part.uvIndices.resize(partIndices);
            part.colorIndices.assign(partIndices, 0);
            for (std::uint32_t i = 0; i + 2 < partIndices; i += 3) {
                // Reverse winding for the handedness conversion.
                const std::uint32_t corners[3] = {
                    static_cast<std::uint32_t>(model->indices[offset + i]),
                    static_cast<std::uint32_t>(model->indices[offset + i + 2]),
                    static_cast<std::uint32_t>(model->indices[offset + i + 1])};
                for (int corner = 0; corner < 3; ++corner) {
                    const std::uint32_t source = corners[corner];
                    std::int32_t& mapped = remap[source];
                    if (mapped < 0) {
                        mapped = static_cast<std::int32_t>(part.vertexMap.size());
                        part.vertexMap.push_back(source);
                    }
                    part.faceIndices[i + corner] = mapped;
                    part.uvIndices[i + corner] = static_cast<std::uint32_t>(mapped);
                }
            }
            // Keep a FaceSet so Blender also gets a material slot.
            auto faceSet = schema.createFaceSet(partName);
            std::vector<std::int32_t> faces(partIndices / 3);
            for (std::size_t f = 0; f < faces.size(); ++f)
                faces[f] = static_cast<std::int32_t>(f);
            OFaceSetSchema::Sample faceSetSample(
                Int32ArraySample(faces.data(), faces.size()));
            faceSet.getSchema().set(faceSetSample);
            out.parts.push_back(std::move(part));
        }
        offset = end;
        if (offset >= indexCount)
            break;
    }
    return !out.parts.empty();
}

bool WriteSample(MMDApp& app, ExportModel& entry, float scale, const AttrOptions& attrs) {
    auto* model = entry.model;
    model->loadComplete = 1; // export even if a display key hid the model
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    UpdateModelVertexBuffers(&app, model, identity);
    const float* positions = nullptr;
    const float* normals = nullptr;
    const float* uvs = nullptr;
    std::uint32_t count = 0;
    if (!SkinnedModelVertexData(model, positions, normals, uvs, count))
        return false;

    std::vector<Imath::V3f> points(count);
    std::vector<Alembic::Abc::N3f> normalValues(count);
    std::vector<Imath::V2f> uvValues(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        points[i] = {positions[i * 3] * scale, positions[i * 3 + 1] * scale,
                     -positions[i * 3 + 2] * scale};
        Imath::V3f normal(-normals[i * 3], -normals[i * 3 + 1], normals[i * 3 + 2]);
        const float length = normal.length();
        if (length > 1e-8f)
            normal /= length;
        normalValues[i] = Alembic::Abc::N3f(normal.x, normal.y, normal.z);
        uvValues[i] = {uvs[i * 2], 1.0f - uvs[i * 2 + 1]};
    }

    for (auto& part : entry.parts) {
        std::vector<Imath::V3f> partPoints;
        std::vector<Alembic::Abc::N3f> partNormals;
        std::vector<Imath::V2f> partUvs;
        partPoints.reserve(part.vertexMap.size());
        partNormals.reserve(part.vertexMap.size());
        partUvs.reserve(part.vertexMap.size());
        for (const std::uint32_t source : part.vertexMap) {
            partPoints.push_back(points[source]);
            partNormals.push_back(normalValues[source]);
            partUvs.push_back(uvValues[source]);
        }
        OPolyMeshSchema::Sample sample;
        sample.setPositions(P3fArraySample(partPoints.data(), partPoints.size()));
        sample.setFaceCounts(Int32ArraySample(part.faceCounts.data(), part.faceCounts.size()));
        sample.setFaceIndices(
            Int32ArraySample(part.faceIndices.data(), part.faceIndices.size()));
        part.mesh.getSchema().set(sample);

        if (attrs.uv) {
            OV2fGeomParam::Sample uvSample(
                V2fArraySample(partUvs.data(), partUvs.size()),
                UInt32ArraySample(part.uvIndices.data(), part.uvIndices.size()),
                kFacevaryingScope);
            part.uvs.set(uvSample);
        }
        if (attrs.normals) {
            ON3fGeomParam::Sample normalSample(
                N3fArraySample(partNormals.data(), partNormals.size()), kVertexScope);
            part.normals.set(normalSample);
        }
        if (attrs.colors) {
            OC3fGeomParam::Sample colorSample(
                C3fArraySample(&part.color, 1),
                UInt32ArraySample(part.colorIndices.data(), part.colorIndices.size()),
                kFacevaryingScope);
            part.colors.set(colorSample);
        }
    }
    return true;
}

// --- small code-built dialog for frame range + scale -----------------------

struct RangeRequest {
    int startFrame = 0;
    int endFrame = 300;
    float scale = 1.0f;
    AttrOptions attrs;
    bool accepted = false;
};

INT_PTR CALLBACK RangeDlgProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* request = reinterpret_cast<RangeRequest*>(GetWindowLongPtrW(dialog, GWLP_USERDATA));
    switch (message) {
    case WM_INITDIALOG: {
        request = reinterpret_cast<RangeRequest*>(lParam);
        SetWindowLongPtrW(dialog, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(request));
        SetDlgItemInt(dialog, 101, static_cast<UINT>(request->startFrame), TRUE);
        SetDlgItemInt(dialog, 102, static_cast<UINT>(request->endFrame), TRUE);
        wchar_t scale[32];
        swprintf_s(scale, L"%g", static_cast<double>(request->scale));
        SetDlgItemTextW(dialog, 103, scale);
        CheckDlgButton(dialog, 104, request->attrs.uv ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, 105, request->attrs.normals ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, 106, request->attrs.colors ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK && request) {
            BOOL okStart = FALSE, okEnd = FALSE;
            const int start = static_cast<int>(GetDlgItemInt(dialog, 101, &okStart, TRUE));
            const int end = static_cast<int>(GetDlgItemInt(dialog, 102, &okEnd, TRUE));
            wchar_t scale[32]{};
            GetDlgItemTextW(dialog, 103, scale, static_cast<int>(_countof(scale)));
            const float value = static_cast<float>(_wtof(scale));
            if (!okStart || !okEnd || end < start || value <= 0.0f) {
                MessageBoxW(dialog, L"Invalid range or scale.", L"Alembic export",
                            MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            request->startFrame = start;
            request->endFrame = end;
            request->scale = value;
            request->attrs.uv = IsDlgButtonChecked(dialog, 104) == BST_CHECKED;
            request->attrs.normals = IsDlgButtonChecked(dialog, 105) == BST_CHECKED;
            request->attrs.colors = IsDlgButtonChecked(dialog, 106) == BST_CHECKED;
            request->accepted = true;
            EndDialog(dialog, IDOK);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void AlignDword(std::vector<BYTE>& buffer) {
    while (buffer.size() % sizeof(DWORD))
        buffer.push_back(0);
}

void AppendWords(std::vector<BYTE>& buffer, const wchar_t* text) {
    const auto* bytes = reinterpret_cast<const BYTE*>(text);
    buffer.insert(buffer.end(), bytes, bytes + (wcslen(text) + 1) * sizeof(wchar_t));
}

void AddControl(std::vector<BYTE>& buffer, DWORD style, short x, short y, short cx, short cy,
                WORD id, const wchar_t* className, const wchar_t* text) {
    AlignDword(buffer);
    DLGITEMTEMPLATE item{};
    item.style = style | WS_CHILD | WS_VISIBLE;
    item.x = x;
    item.y = y;
    item.cx = cx;
    item.cy = cy;
    item.id = id;
    const auto* bytes = reinterpret_cast<const BYTE*>(&item);
    buffer.insert(buffer.end(), bytes, bytes + sizeof(item));
    AppendWords(buffer, className);
    AppendWords(buffer, text);
    WORD extra = 0;
    const auto* extraBytes = reinterpret_cast<const BYTE*>(&extra);
    buffer.insert(buffer.end(), extraBytes, extraBytes + sizeof(extra));
}

bool AskRange(HWND owner, RangeRequest& request) {
    std::vector<BYTE> buffer;
    DLGTEMPLATE dialog{};
    dialog.style = DS_SETFONT | DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    dialog.cdit = 11;
    dialog.x = 0;
    dialog.y = 0;
    dialog.cx = 170;
    dialog.cy = 122;
    const auto* bytes = reinterpret_cast<const BYTE*>(&dialog);
    buffer.insert(buffer.end(), bytes, bytes + sizeof(dialog));
    WORD menu = 0, windowClass = 0;
    for (WORD value : {menu, windowClass}) {
        const auto* valueBytes = reinterpret_cast<const BYTE*>(&value);
        buffer.insert(buffer.end(), valueBytes, valueBytes + sizeof(value));
    }
    AppendWords(buffer, L"Alembic export");
    WORD fontSize = 9;
    const auto* fontBytes = reinterpret_cast<const BYTE*>(&fontSize);
    buffer.insert(buffer.end(), fontBytes, fontBytes + sizeof(fontSize));
    AppendWords(buffer, L"MS Shell Dlg");

    AddControl(buffer, SS_LEFT, 10, 10, 60, 12, 0xFFFF, L"STATIC", L"Start frame");
    AddControl(buffer, WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL, 80, 8, 70, 14, 101, L"EDIT", L"");
    AddControl(buffer, SS_LEFT, 10, 30, 60, 12, 0xFFFF, L"STATIC", L"End frame");
    AddControl(buffer, WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL, 80, 28, 70, 14, 102, L"EDIT", L"");
    AddControl(buffer, SS_LEFT, 10, 50, 60, 12, 0xFFFF, L"STATIC", L"Scale");
    AddControl(buffer, WS_BORDER | ES_AUTOHSCROLL, 80, 48, 70, 14, 103, L"EDIT", L"");
    AddControl(buffer, BS_AUTOCHECKBOX | WS_TABSTOP, 10, 70, 45, 12, 104, L"BUTTON", L"UV");
    AddControl(buffer, BS_AUTOCHECKBOX | WS_TABSTOP, 60, 70, 50, 12, 105, L"BUTTON", L"\u6cd5\u7dda");
    AddControl(buffer, BS_AUTOCHECKBOX | WS_TABSTOP, 115, 70, 55, 12, 106, L"BUTTON",
               L"\u9802\u70b9\u30ab\u30e9\u30fc");
    AddControl(buffer, BS_DEFPUSHBUTTON, 40, 100, 50, 14, IDOK, L"BUTTON", L"Export");
    AddControl(buffer, BS_PUSHBUTTON, 100, 100, 50, 14, IDCANCEL, L"BUTTON", L"Cancel");

    const INT_PTR result = DialogBoxIndirectParamW(
        GetModuleHandleW(nullptr), reinterpret_cast<DLGTEMPLATE*>(buffer.data()), owner,
        RangeDlgProc, reinterpret_cast<LPARAM>(&request));
    return result == IDOK && request.accepted;
}

// Poll Esc without pumping messages: dispatching WM_PAINT here re-enters
// FrameDriver, whose clock-based PlaybackCatchup sees a stale playback
// anchor, finishes "playback" and restores SavedPlaybackPhysicsMode
// (often 0), silently disabling physics for the rest of the export and
// in the editor afterwards.
bool CancelRequested(bool& escWasDown) {
    const bool down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    const bool pressed = down && !escWasDown;
    escWasDown = down;
    return pressed;
}

} // namespace

void ExportAlembic(MMDApp* app) {
    if (!app)
        return;
    HWND owner = static_cast<HWND>(app->Hwnd());

    std::vector<mdl::ModelRecord*> models;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* model = app->ModelSlot(slot);
        if (model && model->vertexCount > 0 && model->indexCount >= 3 && model->indices)
            models.push_back(model);
    }
    if (models.empty()) {
        MessageBoxW(owner, L"No model to export.", L"Alembic export", MB_OK | MB_ICONWARNING);
        return;
    }

    RangeRequest request;
    request.startFrame = 0;
    request.endFrame = app->CurrentFrame() > 0 ? app->CurrentFrame() : 300;
    if (!AskRange(owner, request))
        return;

    files::Path path{};
    if (!files::ChooseOutput(*app, files::Output::Alembic, path))
        return;
    const std::string utf8Path = WideToUtf8(path);
    if (utf8Path.empty())
        return;

    const int savedFrame = app->CurrentFrame();
    const float savedCursor = app->PlaybackCursorSeconds();
    const float savedStartSeconds = app->PlaybackStartSeconds();
    const float savedEndSeconds = app->PlaybackEndSeconds();
    const std::uint32_t savedAnchorLow = app->PlaybackClockAnchorLow();
    const std::uint32_t savedAnchorHigh = app->PlaybackClockAnchorHigh();
    const int savedPhysicsMode = app->PlaybackPhysicsMode();
    const int savedSavedPhysicsMode = app->SavedPlaybackPhysicsMode();
    const std::uint8_t savedPlayback = app->PlaybackActive();
    const std::uint8_t savedMessageSeen = app->state.messageSeen;
    const std::uint8_t savedAccessoryDialog = app->state.accessoryEditDialogOpen;
    const float savedDtBudget = g_CatchupDtBudget;
    std::vector<unsigned char> savedLoadComplete;
    for (auto* model : models)
        savedLoadComplete.push_back(model->loadComplete);

    bool ok = true;
    bool cancelled = false;
    try {
        OArchive archive(Alembic::AbcCoreOgawa::WriteArchive(), utf8Path);
        archive.setCompressionHint(9);
        auto timeSampling = std::make_shared<TimeSampling>(
            1.0 / 30.0, static_cast<double>(request.startFrame) / 30.0);

        std::vector<ExportModel> entries(models.size());
        std::vector<std::string> usedNames;
        for (std::size_t i = 0; i < models.size(); ++i) {
            entries[i].model = models[i];
            BuildModel(entries[i], archive.getTop(), timeSampling, static_cast<int>(i), usedNames,
                       request.attrs);
        }

        // Respect the editor physics mode, except the playback option
        // that forces ON/OFF mode during playback (UpdateBoneFrames).
        const int mode = app->state.playbackAlwaysOnOffMode ? 2 : savedPhysicsMode;
        app->PlaybackPhysicsMode() = mode;
        app->SavedPlaybackPhysicsMode() = mode;
        app->PlaybackActive() = 1;
        app->state.accessoryEditDialogOpen = 0;
        app->state.messageSeen = 2;

        // Simulate from frame 0 so physics history and track cursors do
        // not depend on where the editor indicator happened to be; only
        // write samples from the requested start frame.
        const int simStart = request.startFrame > 0 ? 0 : request.startFrame;
        app->CurrentFrame() = simStart;
        app->PlaybackStartSeconds() = static_cast<float>(simStart) / 30.0f;
        app->PlaybackEndSeconds() = static_cast<float>(request.endFrame) / 30.0f;
        app->PlaybackCursorSeconds() = app->PlaybackStartSeconds();
        app->PlaybackClockAnchorLow() = app->TimeNowLow();
        app->PlaybackClockAnchorHigh() = app->TimeNowHigh();
        for (auto* model : app->state.modelSlots) {
            if (!model)
                continue;
            SeekModelFrame(*model, simStart, mode);
            InitModelTrackCursors(model, app->PlaybackCursorSeconds(), mode);
            // Re-sync rigid bodies with the mode; they may have been left
            // kinematic by an earlier physics-off state.
            ApplyModelBonePhysicsMode(model, mode);
        }
        InitializeSceneTracks(*app);
        PlaybackPoseAdvance(app, 0);
        // Evaluate the start pose and sync kinematic bodies before the
        // physics reset/settle so rigid bodies reset onto the posed model,
        // not the previous editor pose. Mode 0 here matches PhysicsFrame's
        // settle evaluation (keyframe pose, not stale physics readback).
        EvaluateModelPoses(*app, false, 0);
        SyncKinematicBodies(*app);
        app->PhysicsResetPending() = 1;
        g_CatchupDtBudget = kPhysicsStep;
        app->state.messageSeen = 2;
        PhysicsFrame(app, 0);

        bool escWasDown = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        for (int frame = simStart; frame <= request.endFrame; ++frame) {
            if (frame > simStart) {
                const float target = static_cast<float>(frame) / 30.0f;
                float& cursor = app->PlaybackCursorSeconds();
                if (mode >= 1 && app->Physics() && app->Physics()->world) {
                    cursor += kPhysicsStep;
                    while (cursor < target) {
                        PlaybackPoseAdvance(app, 1);
                        EvaluateModelPoses(*app, false, mode);
                        SyncKinematicBodies(*app);
                        StepPhysicsWorld(*app->Physics()->world);
                        cursor += kPhysicsStep;
                    }
                }
                cursor = target;
                app->CurrentFrame() = frame;
                PlaybackPoseAdvance(app, 0);
                g_CatchupDtBudget = kPhysicsStep;
                app->state.messageSeen = 2; // PhysicsFrame gate
                PhysicsFrame(app, 0);
            }
            if (frame >= request.startFrame) {
                for (auto& entry : entries)
                    ok = WriteSample(*app, entry, request.scale, request.attrs) && ok;
            }
            if (CancelRequested(escWasDown)) {
                cancelled = true;
                break;
            }
        }
    } catch (const std::exception& error) {
        ok = false;
        MessageBoxA(owner, error.what(), "Alembic export failed", MB_OK | MB_ICONERROR);
    }

    // Restore the editing session so editor physics keeps working:
    // physics mode (and rigid-body kinematic/dynamic flags), playback
    // clock state, gates, and a settle at the original frame. Physics
    // history itself cannot be restored, matching a frame seek.
    app->PlaybackActive() = savedPlayback;
    app->PlaybackPhysicsMode() = savedPhysicsMode;
    app->SavedPlaybackPhysicsMode() = savedSavedPhysicsMode;
    app->PlaybackStartSeconds() = savedStartSeconds;
    app->PlaybackEndSeconds() = savedEndSeconds;
    app->PlaybackClockAnchorLow() = savedAnchorLow;
    app->PlaybackClockAnchorHigh() = savedAnchorHigh;
    app->state.accessoryEditDialogOpen = savedAccessoryDialog;
    g_CatchupDtBudget = savedDtBudget;
    app->CurrentFrame() = savedFrame;
    for (auto* model : app->state.modelSlots) {
        if (!model)
            continue;
        SeekModelFrame(*model, savedFrame, savedPhysicsMode);
        ApplyModelBonePhysicsMode(model, savedPhysicsMode);
    }
    RefreshAfterFrameApply(app);
    app->PlaybackCursorSeconds() = savedCursor;
    app->state.messageSeen = savedMessageSeen ? savedMessageSeen : 1;
    app->PhysicsResetPending() = 1;
    for (std::size_t i = 0; i < models.size(); ++i)
        models[i]->loadComplete = savedLoadComplete[i];

    if (!cancelled && ok)
        MessageBoxW(owner, L"Alembic export finished.", L"Alembic export", MB_OK);
    else if (cancelled)
        MessageBoxW(owner, L"Alembic export cancelled (partial file kept).", L"Alembic export",
                    MB_OK | MB_ICONWARNING);
}

} // namespace mikudancestudio
