/* Included by the private FreeType gray raster, in 24.8 pixel coordinates. */
#pragma once

static int gray_coverage(int area, int fill)
{
    /* Quantize before taking the magnitude: a tiny negative area covers one unit. */
    int value = area >> (PIXEL_BITS * 2 + 1 - 8);
    if (value < 0)
        value = -value;
    if (fill != INT_MIN) {
        value &= 511;
        if (value > 256)
            value = 512 - value;
    }
    return value > 255 ? 255 : value;
}

#define FT_FILL_RULE(coverage, area, fill) ((coverage) = gray_coverage((area), (fill)))

static FT_Vector gray_midpoint(FT_Vector a, FT_Vector b)
{
    FT_Vector mid = { (FT_Pos)(((FT_Int64)a.x + b.x) / 2),
                      (FT_Pos)(((FT_Int64)a.y + b.y) / 2) };
    return mid;
}

/* Each interpolation truncates toward zero. The raster consumes the high half first. */
static void gray_split_cubic(FT_Vector* arc)
{
    FT_Vector left = gray_midpoint(arc[0], arc[1]);
    FT_Vector center = gray_midpoint(arc[1], arc[2]);
    FT_Vector right = gray_midpoint(arc[2], arc[3]);
    arc[6] = arc[3];
    arc[5] = right;
    arc[4] = gray_midpoint(center, right);
    arc[1] = left;
    arc[2] = gray_midpoint(left, center);
    arc[3] = gray_midpoint(arc[2], arc[4]);
}

static int gray_needs_split(const FT_Vector* arc)
{
    const FT_Int64 dx = (FT_Int64)arc[3].x - arc[0].x;
    const FT_Int64 dy = (FT_Int64)arc[3].y - arc[0].y;
    const FT_Int64 x = FT_ABS(dx), y = FT_ABS(dy);
    /* Legacy chord estimate in 8.8 weights, capped before the cross products. */
    const FT_Int64 length = (236 * FT_MAX(x, y) + 97 * FT_MIN(x, y)) >> 8;
    if (length >= 32768)
        return 1;

    const FT_Int64 tolerance = length * (ONE_PIXEL / 6);
    const FT_Int64 squared = dx * dx + dy * dy;
    for (int i = 1; i <= 2; ++i) {
        FT_Int64 cx = (FT_Int64)arc[i].x - arc[0].x;
        FT_Int64 cy = (FT_Int64)arc[i].y - arc[0].y;
        FT_Int64 along = cx * dx + cy * dy;
        if (along < 0 || along > squared || FT_ABS(cx * dy - cy * dx) > tolerance)
            return 1;
    }
    return 0;
}
