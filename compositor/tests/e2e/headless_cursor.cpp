// LD_PRELOADed by the scenes that need a hardware cursor, like the one of a real output: the headless
// output accepts any cursor image and drops it. Hyprland then neither draws nor damages the cursor,
// and a moving pointer changes nothing on the screen but the light on the glass.
#include <aquamarine/backend/Headless.hpp>
#include <aquamarine/output/Output.hpp>
#include <drm_fourcc.h>

namespace Aquamarine {
uint32_t CHeadlessBackend::capabilities() { return AQ_BACKEND_CAPABILITY_POINTER; }
bool IOutput::setCursor(Hyprutils::Memory::CSharedPointer<IBuffer>, const Hyprutils::Math::Vector2D&) { return true; }
void IOutput::moveCursor(const Hyprutils::Math::Vector2D&, bool) {}
void IOutput::setCursorVisible(bool) {}
bool IOutput::hasCursorPlane() const { return true; }
Hyprutils::Math::Vector2D IOutput::cursorPlaneSize() { return {-1, -1}; }
std::vector<SDRMFormat> CHeadlessBackend::getCursorFormats() { return {SDRMFormat{DRM_FORMAT_ARGB8888, {DRM_FORMAT_MOD_LINEAR}}}; }
} // namespace Aquamarine
