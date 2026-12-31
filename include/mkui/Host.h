#pragma once

#include "mkui/Types.h"

#include <functional>
#include <string>
#include <vector>

// What the runtime asks of the program that uses it (the engine's mealkit/ui/ glue). Files are asset paths ("ui/hud.ui", "fonts/a.ttf").
namespace mkui {

// What Host::actionInputs answers for an action bound like in the engine's input.bindings (kind Button, Axis, Axis2, Delta, Delta2; empty
// is Button): the first key of a button, the pair of an axis, W A S D of a move, or the first mouse word; a gamepad's button or stick
std::string bindingInputs(std::string_view kind, std::string_view keys, std::string_view mouse, std::string_view pad, bool gamepad);

enum class LogLevel : u8 { Info, Warn };
enum class AtlasKind : u8 { Glyphs, Images }; // glyph SDF (1 byte per pixel), UI images (RGBA 4 bytes)
inline constexpr u32 kAtlasSize = 2048;       // a page of either atlas is kAtlasSize × kAtlasSize
inline constexpr u32 kMaxAtlasPages = 8;

class Host {
public:
    virtual ~Host() = default;
    virtual bool readFile(const std::string& assetPath, std::string& out) = 0;
    virtual u64 fileTime(const std::string& assetPath) = 0; // change stamp, 0 if missing
    virtual std::vector<std::string> listFiles(const std::string& assetFolder, const char* extension) = 0; // file names (no folder)
    virtual void log(LogLevel level, const std::string& message) = 0;
    // String table text for a key (the key itself if there's no table). The reference stays valid until the next call
    virtual const std::string& text(const std::string& key) = 0;
    // What is bound to a game action on the device used last, for "<action:confirm>" in texts: "key.E", "mouse.Left", "pad.A", several
    // with spaces between ("key.W key.A key.S key.D"), empty when nothing is. false if there is no such action. Asked again every
    // frame, so a text follows the device and the player's bindings
    virtual bool actionInputs(const std::string& /*action*/, std::string& /*inputs*/) { return false; }
    // The clipboard's text, for text inputs. false when there is none
    virtual bool clipboard(std::string& /*text*/) { return false; }
    virtual void setClipboard(const std::string& /*text*/) {}
    // PNG/JPEG → RGBA8. false if it can't be decoded
    virtual bool decodeImage(const std::string& bytes, u32& width, u32& height, std::vector<u8>& rgba) = 0;
    // For pictures that load beside the game (System::setImageStreaming). runJob starts a job on another thread, a few at a time are asked for.
    // false: there is none now, and System::render loads the picture itself, within its budget. A job that hasn't begun when the System is gone
    // does nothing; one that runs is waited for. It calls loadImage: a host that takes jobs makes that one safe on any thread
    virtual bool runJob(std::function<void()> /*job*/) { return false; }
    virtual bool loadImage(const std::string& assetPath, u32& width, u32& height, std::vector<u8>& rgba) {
        std::string bytes;
        return readFile(assetPath, bytes) && decodeImage(bytes, width, height, rgba);
    }
    // The size decodeImage would give, without decoding (main thread): what is as large as its picture gets its place before the picture is there.
    // false: not known, such a picture is loaded on the spot
    virtual bool imageSize(const std::string& /*assetPath*/, u32& /*width*/, u32& /*height*/) { return false; }
    // What to show for "live:<name>" before the program has given it (System::setPicture): a tool's stand-in. false: nothing is drawn
    virtual bool standInPicture(const std::string& /*name*/, u32& /*width*/, u32& /*height*/, std::vector<u8>& /*rgba*/) { return false; }
    // How many pages an atlas may grow to (at most kMaxAtlasPages). A page more is only used once a single frame fills the ones before it.
    // With more than one, what is drawn from page p has p added to its u coordinates (Quad::uv, atlasPage), and uploads for it come with
    // p * kAtlasSize added to x
    virtual u32 atlasPages(AtlasKind /*atlas*/) { return 1; }
    // Whether what draws the quads knows layers ("blur", kQuadLayer in Ui.h). Without it a blurred node is drawn sharp
    virtual bool drawsLayers() { return false; }
    // Copies pixels into an atlas region (no-op when there's nothing to draw with: layout-only use). A region lies in one page
    virtual void uploadAtlas(AtlasKind atlas, u32 x, u32 y, u32 w, u32 h, const u8* pixels) = 0;
};

// ---------------------------------------------------------------- View model binding

// A view model value. type is opaque to the runtime (the host's type description), data points at the value
struct Model {
    const void* type = nullptr;
    void* data = nullptr;
    explicit operator bool() const { return type != nullptr; }
};

enum class ValueKind : u8 { Other, Bool, Int, UInt, Float, Ticks, Color, String, Array, Struct };

struct Value {
    ValueKind kind = ValueKind::Other;
    u32 size = 0;  // bytes (Int/UInt: 1, 2, 4, 8)
    void* data = nullptr;
    const void* info = nullptr; // the host's own description of the value (for Binder::format)
    const std::vector<std::string>* enumNames = nullptr; // integer enums: names shown for 0, 1, 2 ...
    f64 ticksPerSecond = 60.0;                           // Ticks: shown as seconds
    // Array: fixed slots; the list shows the first min(count, <field>Count) of them
    u32 count = 0;
    u32 elementSize = 0;
    ValueKind elementKind = ValueKind::Other;
    const void* elementType = nullptr; // Model::type of a Struct element
};

class Binder {
public:
    virtual ~Binder() = default;
    // Field path ("score", "players[2].name", "stats.hp") inside a model
    virtual bool resolve(const Model& model, const std::string& path, Value& out) const = 0;
    virtual const char* typeName(const Model& model) const = 0;
    // Text for kinds the runtime doesn't format itself (ValueKind::Other)
    virtual void format(const Value& value, std::string& out) const = 0;
};

} // namespace mkui
