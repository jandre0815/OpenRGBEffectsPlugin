/*---------------------------------------------------------*\
| SpaPodUtils.cpp                                           |
|                                                           |
|   OpenRGB Effects Plugin SPA Pod Utilities                |
|                                                           |
|   This file is part of the OpenRGB Effects Plugin project |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "SpaPodUtils.h"

#include <spa/param/video/format-utils.h>

spa_pod* SpaPodUtils::CreateFormatOptions(spa_pod_builder* builder, const struct spa_rectangle* resolution, unsigned int framerate) {

    spa_pod_frame frames[2];
    spa_pod_builder_push_object(builder, &frames[0], SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(builder, SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video), 0);
    spa_pod_builder_add(builder, SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw), 0);
    spa_pod_builder_add(builder, SPA_FORMAT_VIDEO_format,
                        SPA_POD_CHOICE_ENUM_Id(5,
                                               SPA_VIDEO_FORMAT_BGRA,
                                               SPA_VIDEO_FORMAT_BGRA,
                                               SPA_VIDEO_FORMAT_BGRx,
                                               SPA_VIDEO_FORMAT_RGBA,
                                               SPA_VIDEO_FORMAT_RGBx), 0);

    struct spa_rectangle min_resolution = SPA_RECTANGLE(1, 1);
    struct spa_rectangle max_resolution = SPA_RECTANGLE(8192, 8192);
    struct spa_rectangle def_resolution = (resolution && resolution->width && resolution->height) ? *resolution : SPA_RECTANGLE(1920, 1080);

    spa_pod_builder_add(builder, SPA_FORMAT_VIDEO_size,
                        SPA_POD_CHOICE_RANGE_Rectangle(&def_resolution, &min_resolution, &max_resolution), 0);

    spa_fraction pwFramerateMin = SPA_FRACTION(0, 1);
    spa_fraction pwFramerateMax = SPA_FRACTION(framerate, 1);

    spa_pod_builder_add(builder, SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&pwFramerateMin),0);
    spa_pod_builder_add(builder, SPA_FORMAT_VIDEO_maxFramerate, SPA_POD_CHOICE_RANGE_Fraction(&pwFramerateMax, &pwFramerateMin, &pwFramerateMax),0);

    return static_cast<spa_pod*>(spa_pod_builder_pop(builder, &frames[0]));
}
