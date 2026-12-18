#include "modules/visual/wings_surface.hpp"
#include <cassert>
#include <cmath>
#include <limits>

using namespace bettertools::modules::wings;

static bool close(float a, float b, float epsilon = 1e-4f) {
    return std::fabs(a - b) <= epsilon;
}

int main() {
    const Vec3 origin{10.0f, 4.0f, 20.0f};
    const Vec3 right{-1.0f, 0.0f, 0.0f};
    const Vec3 forward{0.0f, 0.0f, 1.0f};

    // The default pose stays byte-for-byte equivalent in orientation and
    // placement: local +x is left and local +z is the player's back.
    const Vec3 standing = modelPointToWorld(2.0f, 21.0f, 2.0f, origin, right, forward);
    assert(close(standing.x, 10.125f));
    assert(close(standing.y, 4.0f + 21.0f / 16.0f));
    assert(close(standing.z, 19.875f));

    // Pitch rotates about the shoulder pivot instead of about the feet.
    const Vec3 pivot = applyBodyPitch({0.0f, kBodyPosePivotY, 0.0f}, -kPi / 2.0f);
    assert(close(pivot.x, 0.0f));
    assert(close(pivot.y, kBodyPosePivotY));
    assert(close(pivot.z, 0.0f));

    // Positive actor pitch means looking down. After the caller's sign
    // conversion, the upper torso (and wings) tips toward local -z, the front.
    const Vec3 upper = applyBodyPitch({0.0f, kBodyPosePivotY + 16.0f, 0.0f}, -kPi / 2.0f);
    assert(close(upper.y, kBodyPosePivotY));
    assert(close(upper.z, -16.0f));

    const Vec3 posedWorld = modelPointToWorld(
        0.0f, kBodyPosePivotY + 16.0f, 0.0f, origin, right, forward, -kPi / 2.0f);
    assert(close(posedWorld.z, origin.z + 1.0f));

    // The attachment remains at the existing height while standing and lowers
    // monotonically as the interpolated player bounds become crouched/swimming.
    assert(close(bodyAttachmentYOffset(1.8f), 0.0f));
    assert(close(bodyAttachmentYOffset(1.5f), -0.21875f));
    assert(close(bodyAttachmentYOffset(0.6f), -0.875f));
    assert(close(bodyAttachmentYOffset(0.2f), bodyAttachmentYOffset(0.6f)));
    assert(close(bodyAttachmentYOffset(2.0f), 0.0f));
    assert(close(bodyAttachmentYOffset(std::numeric_limits<float>::quiet_NaN()), 0.0f));

    const Vec3 bodyCenter{0.0f, 0.0f, 0.0f};
    assert(cameraSeesBackSide({0.0f, 0.0f, -3.0f}, bodyCenter, right, forward));
    assert(!cameraSeesBackSide({0.0f, 0.0f, 3.0f}, bodyCenter, right, forward));
    assert(cameraSeesBackSide({0.0f, 3.0f, 0.0f}, bodyCenter, right, forward, -kPi / 2.0f));
    assert(close(cameraBackness({0.0f, 3.0f, 0.0f}, bodyCenter,
                               right, forward, -kPi / 2.0f), 1.0f));
}
