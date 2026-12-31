#include <stdlib.h>
#include <assert.h>
#include <math.h>

#include "control.h"
#include "dosbox.h"
#include "logging.h"
#include "render.h"
#include "sdlmain.h"

#include <vector>

#include <output/output_tools_xbrz.h>

using namespace std;

#if C_XBRZ

#include <libs/xBRZ/xbrz_tools.h>

struct SDL_xBRZ sdl_xbrz;

void xBRZ_Initialize()
{
    Section_prop* section = static_cast<Section_prop *>(control->GetSection("render"));

    LOG(LOG_MISC, LOG_DEBUG)("Early init (renderer): xBRZ options");

    // set some defaults
    sdl_xbrz.task_granularity = 16;
    sdl_xbrz.max_scale_factor = xbrz::SCALE_FACTOR_MAX;

    // read options related to xBRZ here
    Prop_multival* prop = section->Get_multival("scaler");
    std::string scaler = prop->GetSection()->Get_string("type");
    sdl_xbrz.enable = ((scaler == "xbrz") || (scaler == "xbrz_bilinear"));
    sdl_xbrz.postscale_bilinear = (scaler == "xbrz_bilinear");
    xBRZ_Change_Options(section);
}

void xBRZ_Change_Options(Section_prop* section)
{
    sdl_xbrz.task_granularity = section->Get_int("xbrz slice");
    sdl_xbrz.fixed_scale_factor = section->Get_int("xbrz fixed scale factor");
    sdl_xbrz.max_scale_factor = section->Get_int("xbrz max scale factor");
    if ((sdl_xbrz.max_scale_factor < 2) || (sdl_xbrz.max_scale_factor > xbrz::SCALE_FACTOR_MAX))
        sdl_xbrz.max_scale_factor = xbrz::SCALE_FACTOR_MAX;
    if ((sdl_xbrz.fixed_scale_factor < 2) || (sdl_xbrz.fixed_scale_factor > xbrz::SCALE_FACTOR_MAX))
        sdl_xbrz.fixed_scale_factor = 0;
}

// returns true if scaling possible/enabled, false otherwise
bool xBRZ_SetScaleParameters(int srcWidth, int srcHeight, int dstWidth, int dstHeight)
{
    sdl_xbrz.scale_factor = (sdl_xbrz.fixed_scale_factor == 0) ?
        static_cast<int>(std::sqrt((double)dstWidth * dstHeight / (srcWidth * srcHeight)) + 0.5) :
        sdl_xbrz.fixed_scale_factor;

    // enable minimal scaling if upscale is still possible but requires post-downscale
    // having aspect ratio correction on always implies enabled scaler because it gives better quality than DOSBox own method
    if (sdl_xbrz.scale_factor == 1 && (render.aspect || dstWidth > srcWidth || dstHeight > srcHeight))
        sdl_xbrz.scale_factor = 2;

    if (sdl_xbrz.scale_factor >= 2)
    {
        // ok to scale, now clamp scale factor if corresponding max option is set
        sdl_xbrz.scale_factor = min(sdl_xbrz.scale_factor, sdl_xbrz.max_scale_factor);
        sdl_xbrz.scale_on = true;
    }
    else
    {
        // scaling impossible
        sdl_xbrz.scale_on = false;
    }

    return sdl_xbrz.scale_on;
}

void xBRZ_Render(const uint32_t* renderBuf, uint32_t* xbrzBuf, const uint16_t *changedLines, const int srcWidth, const int srcHeight, int scalingFactor)
{
#ifdef XBRZ_PPL
    if (changedLines) // perf: in worst case similar to full input scaling
    {
        concurrency::task_group tg; // perf: task_group is slightly faster than pure parallel_for

        int yLast = 0;
        Bitu y = 0, index = 0;
        while (y < sdl.draw.height)
        {
            if (!(index & 1))
                y += changedLines[index];
            else
            {
                const int sliceFirst = (int)y;
                const int sliceLast = (int)y + changedLines[index];
                y += changedLines[index];

                int yFirst = max(yLast, sliceFirst - 2); // we need to update two adjacent lines as well since they are analyzed by xBRZ!
                yLast = min(srcHeight, sliceLast + 2);   // (and make sure to not overlap with last slice!)
                for (int i = yFirst; i < yLast; i += sdl_xbrz.task_granularity)
                {
                    tg.run([=] { 
                        const int iLast = min(i + sdl_xbrz.task_granularity, yLast);
                        xbrz::scale(scalingFactor, renderBuf, xbrzBuf, srcWidth, srcHeight, xbrz::ColorFormat::rgb, xbrz::ScalerCfg(), i, iLast);
                    });
                }
            }
            index++;
        }
        tg.wait();
    }
    else // process complete input image
    {
        concurrency::task_group tg;
        for (int i = 0; i < srcHeight; i += sdl_xbrz.task_granularity)
        {
            tg.run([=] { 
                const int iLast = min(i + sdl_xbrz.task_granularity, srcHeight);
                xbrz::scale(scalingFactor, renderBuf, xbrzBuf, srcWidth, srcHeight, xbrz::ColorFormat::rgb, xbrz::ScalerCfg(), i, iLast);
            });
        }
        tg.wait();
    }
#else
    /* non-PPL for non-Windows.
    * combine the code above, cleanly, if possible. */
    if (changedLines)
    {
        int yLast = 0;
        Bitu y = 0, index = 0;
        while (y < sdl.draw.height)
        {
            if (!(index & 1))
                y += changedLines[index];
            else
            {
                const int sliceFirst = int(y);
                const int sliceLast = int(y + changedLines[index]);
                y += changedLines[index];

                int yFirst = max(yLast, sliceFirst - 2); // we need to update two adjacent lines as well since they are analyzed by xBRZ!
                yLast = min(srcHeight, sliceLast + 2);  // (and make sure to not overlap with last slice!)
                xbrz::scale((size_t)scalingFactor, renderBuf, xbrzBuf, srcWidth, srcHeight, xbrz::ColorFormat::rgb, xbrz::ScalerCfg(), yFirst, yLast);
            }
            index++;
        }
    }
    else // process complete input image
    {
        xbrz::scale((size_t)scalingFactor, renderBuf, xbrzBuf, srcWidth, srcHeight, xbrz::ColorFormat::rgb, xbrz::ScalerCfg(), 0, srcHeight);
    }
#endif /*XBRZ_PPL*/
}

#endif /*C_XBRZ*/

#if C_XBRZ || C_SURFACE_POSTRENDER_ASPECT

void xBRZ_PostScale(uint8_t* src, const int srcWidth, const int srcHeight, const int srcPitch, 
                    uint8_t* tgt, const int tgtWidth, const int tgtHeight, const int tgtPitch, 
                    const bool bilinear, const int task_granularity)
{
    (void)task_granularity;

# if defined(XBRZ_PPL)
    if (bilinear) {
        concurrency::task_group tg;
        xBRZ_BilinearScaleBuildLookup(srcWidth, srcHeight, tgtWidth, tgtHeight);
        for (int i = 0; i < tgtHeight; i += task_granularity)
            tg.run([=] {
                const int iLast = min(i + task_granularity, tgtHeight);
                xBRZ_BilinearScaleWithPitch(src, srcWidth, srcPitch, srcHeight, tgt, tgtWidth, tgtPitch, tgtHeight, i, iLast);
            });
        tg.wait();
    }
    else
    {
        concurrency::task_group tg;
        xBRZ_NearestNeighborScaleBuildLookup(srcWidth, srcHeight, tgtWidth, tgtHeight);
        for (int i = 0; i < tgtHeight; i += task_granularity)
            tg.run([=] {
                const int iLast = min(i + task_granularity, tgtHeight);
                xBRZ_NearestNeighborScaleWithPitch(src, srcWidth, srcPitch, srcHeight, tgt, tgtWidth, tgtPitch, tgtHeight, i, iLast);
            });
        tg.wait();
    }
#else
    if(bilinear)
    {
        xBRZ_BilinearScaleBuildLookup(srcWidth, srcHeight, tgtWidth, tgtHeight);
        xBRZ_BilinearScaleWithPitch(src, srcWidth, srcPitch, srcHeight, tgt, tgtWidth, tgtPitch, tgtHeight, 0, tgtHeight);
    } else {
        xBRZ_NearestNeighborScaleBuildLookup(srcWidth, srcHeight, tgtWidth, tgtHeight);
        xBRZ_NearestNeighborScaleWithPitch(src, srcWidth, srcPitch, srcHeight, tgt, tgtWidth, tgtPitch, tgtHeight, 0, tgtHeight);
    }
#endif
}

void xBRZ_CopyWithPitch(uint8_t* srcBuf, const int srcWidth, const int srcPitch, const int srcHeight,
    uint8_t* tgtBuf, const int tgtWidth, const int tgtPitch, const int tgtHeight,
    int yFirst, int yLast)
{
    int xLast = std::min(srcWidth, tgtWidth);
    yFirst = std::max(yFirst, 0);
    yLast = std::min(srcHeight, std::min(yLast, tgtHeight));
    if(yFirst >= yLast || srcHeight <= 0 || srcWidth <= 0 || srcPitch <= 0 || tgtWidth <= 0 || tgtHeight <= 0 || tgtPitch <= 0) return;

    uint8_t* srcLine = srcBuf + yFirst * srcPitch;
    uint8_t* tgtLine = tgtBuf + yFirst * tgtPitch;
    int copySize = xLast * sizeof(uint32_t);
    for(int y = yFirst; y < yLast; ++y)
    {
        memcpy(tgtLine, srcLine, copySize);
        srcLine += srcPitch;
        tgtLine += tgtPitch;
    }
}

struct xBRZ_NearestNeighborScale_Lookup_Struct
{
    int srcWidth = -1;
    int tgtWidth = -1;
    std::vector<int> xLookup;
};
xBRZ_NearestNeighborScale_Lookup_Struct xBRZ_NearestNeighborScale_Lookup;

void xBRZ_NearestNeighborScaleBuildLookup(const int srcWidth, const int srcHeight, const int tgtWidth, const int tgtHeight)
{
    if(srcHeight <= 0 || srcWidth <= 0 || tgtWidth <= 0 || tgtHeight <= 0) return;

    // build X lookup table if it is not yet built for source/target widths
    if(xBRZ_NearestNeighborScale_Lookup.srcWidth != srcWidth || xBRZ_NearestNeighborScale_Lookup.tgtWidth != tgtWidth) {
        xBRZ_NearestNeighborScale_Lookup.srcWidth = srcWidth;
        xBRZ_NearestNeighborScale_Lookup.tgtWidth = tgtWidth;
        xBRZ_NearestNeighborScale_Lookup.xLookup.resize(tgtWidth);
        for(int x = 0; x < tgtWidth; ++x)
            xBRZ_NearestNeighborScale_Lookup.xLookup[x] = srcWidth * x / tgtWidth;
    }
}

void xBRZ_NearestNeighborScaleWithPitch(uint8_t* srcBuf, const int srcWidth, const int srcPitch, const int srcHeight,
    uint8_t* tgtBuf, const int tgtWidth, const int tgtPitch, const int tgtHeight,
    int yFirst, int yLast)
{
    yFirst = std::max(yFirst, 0);
    yLast = std::min(tgtHeight, yLast);
    if(yFirst >= yLast || srcHeight <= 0 || srcWidth <= 0 || srcPitch <= 0 || tgtWidth <= 0 || tgtHeight <= 0 || tgtPitch <= 0) return;

    uint8_t* tgtLine = tgtBuf + yFirst * tgtPitch;
    for(int y = yFirst; y < yLast; ++y)
    {
        uint32_t* srcLineCur = reinterpret_cast<uint32_t*>(srcBuf + (srcHeight * y / tgtHeight) * srcPitch);
        uint32_t* tgtLineCur = reinterpret_cast<uint32_t*>(tgtLine);
        for(int x = 0; x < tgtWidth; ++x)
            *tgtLineCur++ = srcLineCur[xBRZ_NearestNeighborScale_Lookup.xLookup[x]];
        tgtLine += tgtPitch;
    }
}

// built from xBRZ library bilinear scale code, optimizing for multiple and taskset runs (one-time lookup generation)
struct xBRZ_BilinearScale_XLookup_Struct
{
    int x1 = 0;
    int x2 = 0;
    double xx1 = 0;
    double x2x = 0;
};
struct xBRZ_BilinearScale_Lookup_Struct
{
    int srcWidth = -1;
    int tgtWidth = -1;
    std::vector<struct xBRZ_BilinearScale_XLookup_Struct> xLookup;
};
xBRZ_BilinearScale_Lookup_Struct xBRZ_BilinearScale_Lookup;

void xBRZ_BilinearScaleBuildLookup(const int srcWidth, const int srcHeight, const int tgtWidth, const int tgtHeight)
{
    if(srcHeight <= 0 || srcWidth <= 0 || tgtWidth <= 0 || tgtHeight <= 0) return;

    // build X lookup table if it is not yet built for source/target widths
    if(xBRZ_BilinearScale_Lookup.srcWidth != srcWidth || xBRZ_BilinearScale_Lookup.tgtWidth != tgtWidth) {
        xBRZ_BilinearScale_Lookup.srcWidth = srcWidth;
        xBRZ_BilinearScale_Lookup.tgtWidth = tgtWidth;
        xBRZ_BilinearScale_Lookup.xLookup.resize(tgtWidth);

        const double scaleX = static_cast<double>(tgtWidth) / srcWidth;
        for(int x = 0; x < tgtWidth; ++x) {
            const int x1 = srcWidth * x / tgtWidth;
            const double xx1 = x / scaleX - x1;
            const double x2x = 1 - xx1;
            xBRZ_BilinearScale_Lookup.xLookup[x] = { x1, ((x1 + 1) != srcWidth) ? x1 + 1 : x1, xx1, x2x };
        }
    }
}

void xBRZ_BilinearScaleWithPitch(uint8_t* srcBuf, const int srcWidth, const int srcPitch, const int srcHeight,
    uint8_t* tgtBuf, const int tgtWidth, const int tgtPitch, const int tgtHeight,
    int yFirst, int yLast)
{
    yFirst = std::max(yFirst, 0);
    yLast = std::min(tgtHeight, yLast);
    if(yFirst >= yLast || srcHeight <= 0 || srcWidth <= 0 || srcPitch <= 0 || tgtWidth <= 0 || tgtHeight <= 0 || tgtPitch <= 0) return;

    uint8_t* tgtLine = tgtBuf + yFirst * tgtPitch;
    const double scaleY = static_cast<double>(tgtHeight) / srcHeight;
    for(int y = yFirst; y < yLast; ++y)
    {
        const int y1 = srcHeight * y / tgtHeight;
        const int y2 = ((y1 + 1) != srcHeight) ? y1 + 1 : y1;
        const double yy1 = y / scaleY - y1;
        const double y2y = 1 - yy1;

        uint32_t* srcLine1Cur = reinterpret_cast<uint32_t*>(srcBuf + y1 * srcPitch);
        uint32_t* srcLine2Cur = reinterpret_cast<uint32_t*>(srcBuf + y2 * srcPitch);
        uint32_t* tgtLineCur = reinterpret_cast<uint32_t*>(tgtLine);
        for(int x = 0; x < tgtWidth; ++x) {
            const xBRZ_BilinearScale_XLookup_Struct& xLookup = xBRZ_BilinearScale_Lookup.xLookup[x];
            const int x1 = xLookup.x1;
            const int x2 = xLookup.x2;
            const double xx1 = xLookup.xx1;
            const double x2x = xLookup.x2x;

            const double x2xy2y = x2x * y2y;
            const double xx1y2y = xx1 * y2y;
            const double x2xyy1 = x2x * yy1;
            const double xx1yy1 = xx1 * yy1;

            uint32_t pix11 = srcLine1Cur[x1];
            uint32_t pix21 = srcLine1Cur[x2];
            uint32_t pix12 = srcLine2Cur[x1];
            uint32_t pix22 = srcLine2Cur[x2];

            // we use non-alpha RGB format, so alpha is always 0xFF and alpha calculations are omitted
            *tgtLineCur++ = xbrz::makePixel(
                0xFF,
                xbrz::byteRound(x2xy2y * ((pix11 >> 16) & 0xFF) + xx1y2y * ((pix21 >> 16) & 0xFF) + x2xyy1 * ((pix12 >> 16) & 0xFF) + xx1yy1 * ((pix22 >> 16) & 0xFF)),
                xbrz::byteRound(x2xy2y * ((pix11 >> 8) & 0xFF) + xx1y2y * ((pix21 >> 8) & 0xFF) + x2xyy1 * ((pix12 >> 8) & 0xFF) + xx1yy1 * ((pix22 >> 8) & 0xFF)),
                xbrz::byteRound(x2xy2y * (pix11 & 0xFF) + xx1y2y * (pix21 & 0xFF) + x2xyy1 * (pix12 & 0xFF) + xx1yy1 * (pix22 & 0xFF))
            );
        }
        tgtLine += tgtPitch;
    }
}

#endif /*C_XBRZ || C_SURFACE_POSTRENDER_ASPECT*/
