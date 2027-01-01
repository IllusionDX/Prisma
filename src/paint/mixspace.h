#ifndef PRISMA_PAINT_MIXSPACE_H
#define PRISMA_PAINT_MIXSPACE_H

namespace prisma {

// The colour space the wet mixture blends in when perceptual mixing is on: each channel
// goes through a transfer curve whose strength is the brush's linearity level (0 is the
// identity curve, 4 the full one), a 3x3 matrix onto the cone response of the primaries
// white-balanced on the white point, and a perceptual transfer curve. A round trip through
// the space is the identity at every level.
void mixSpaceTo(float r, float g, float b, int linearity, float &x, float &y, float &z);
void mixSpaceFrom(float x, float y, float z, int linearity, float &r, float &g, float &b);

} // namespace prisma

#endif // PRISMA_PAINT_MIXSPACE_H
