#include "renderer.h"

/* The engine stores world positions and camera axes in 16.16 fixed point. */
#define CAMERA_UNIT 65536.0

static double vector_length(double x, double y, double z)
{
    double length;
    __asm__("fsqrt" : "=t"(length) : "0"(x*x + y*y + z*z));
    return length;
}

static int rounded(double value)
{
    int result;
    __asm__("fistpl %0" : "=m"(result) : "t"(value) : "st");
    return result;
}

/* The look-at camera constructs its up axis from forward and right.
   Both must be unit length or the projected aspect varies with distance. */
void API engineNormalizeCameraAxis(int *axis)
{
    double length = vector_length(axis[0], axis[1], axis[2]);
    if (length == 0) return;
    double scale = CAMERA_UNIT / length;
    axis[0] = rounded(axis[0] * scale);
    axis[1] = rounded(axis[1] * scale);
    axis[2] = rounded(axis[2] * scale);
}

/* The trackside camera starts zooming at six world units. Scale the
   current lens on both axes so crossing that distance is continuous. */
void API engineReplayZoom(const int *target, const int *eye, float *lens, int *screen)
{
    double distance = vector_length((double)target[0] - eye[0],
                                    (double)target[1] - eye[1],
                                    (double)target[2] - eye[2]);
    double zoom = distance * (1.0 / (6 * CAMERA_UNIT));
    if (zoom <= 1) return;
    for (int i = 0; i < 2; ++i) {
        lens[i] = (float)(lens[i] * zoom);
        screen[i] = rounded(lens[i]);
    }
}
