/*---------------------------------------------------------*\
| Fire.cpp                                                  |
|                                                           |
|   OpenRGB Effects Plugin Fire Effect                      |
|                                                           |
|   A heat simulation on the zone's matrix: flames burst    |
|   out of a glowing coal bed in the bottom row and travel  |
|   upward row by row, cooling as they rise ("Fireplace"),  |
|   or a dense flickering blaze ("Blaze"). Heat is mapped   |
|   to colour through a palette. Optionally a share of the  |
|   LEDs is dimmed, slowly swapping, for extra depth.       |
|                                                           |
|   This file is part of the OpenRGB Effects Plugin project |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include <algorithm>
#include <cmath>
#include <ctime>
#include "Fire.h"

REGISTER_EFFECT(Fire);

/*---------------------------------------------------------*\
| Linear and single zones are simulated on a grid of this   |
| height and show the row FIRE_LINEAR_ROW (mid flame)       |
\*---------------------------------------------------------*/
#define FIRE_LINEAR_ROWS    6
#define FIRE_LINEAR_ROW     3

/*---------------------------------------------------------*\
| Speed at which the flame parameters were tuned (= the     |
| default); the slider scales simulation time relative to it|
\*---------------------------------------------------------*/
#define FIRE_TUNED_SPEED    130.0f

/*---------------------------------------------------------*\
| Index of "Custom" in the colour combo box (after the      |
| built-in palettes)                                        |
\*---------------------------------------------------------*/
#define FIRE_PALETTE_CUSTOM 4

/*---------------------------------------------------------*\
| Palettes: heat 0..1 to colour; order matches the combo box|
\*---------------------------------------------------------*/
const std::vector<std::vector<FireHeatStop>> Fire::palettes =
{
    /* Green-Blue */
    {
        {0.00f, ToRGBColor(  0,   0,   0)}, {0.12f, ToRGBColor(  0,   0,  50)},
        {0.25f, ToRGBColor(  0,  15, 160)}, {0.38f, ToRGBColor(  0, 110, 210)},
        {0.50f, ToRGBColor(  0, 210, 120)}, {0.65f, ToRGBColor(  0, 255,  50)},
        {1.00f, ToRGBColor(  0, 255, 110)},
    },
    /* Wood */
    {
        {0.00f, ToRGBColor(  0,   0,   0)}, {0.15f, ToRGBColor( 35,   0,   0)},
        {0.35f, ToRGBColor(140,   6,   0)}, {0.55f, ToRGBColor(230,  35,   0)},
        {0.75f, ToRGBColor(255,  85,   0)}, {0.92f, ToRGBColor(255, 140,  10)},
        {1.00f, ToRGBColor(255, 190,  40)},
    },
    /* Fire */
    {
        {0.00f, ToRGBColor(  0,   0,   0)}, {0.20f, ToRGBColor( 60,   0,   0)},
        {0.45f, ToRGBColor(200,  10,   0)}, {0.70f, ToRGBColor(255,  70,   0)},
        {0.90f, ToRGBColor(255, 150,   0)}, {1.00f, ToRGBColor(255, 210,  40)},
    },
    /* Red-Green */
    {
        {0.00f, ToRGBColor(  0,   0,   0)}, {0.20f, ToRGBColor( 70,   0,   0)},
        {0.45f, ToRGBColor(220,   0,   0)}, {0.65f, ToRGBColor(200,  90,   0)},
        {0.85f, ToRGBColor( 60, 220,   0)}, {1.00f, ToRGBColor( 20, 255,  20)},
    },
};

Fire::Fire(QWidget *parent) :
    RGBEffect(parent),
    ui(new Ui::Fire)
{
    ui->setupUi(this);

    SetDynamicStrings();
    EffectDetails.EffectClassName       = ClassName();
    EffectDetails.IsReversable          = false;
    EffectDetails.SupportsRandom        = false;
    EffectDetails.MaxSpeed              = 300;
    EffectDetails.MinSpeed              = 10;
    EffectDetails.UserColors            = 0;
    EffectDetails.HasCustomSettings     = true;
    EffectDetails.ExpandCustomSettings  = true;

    SetSpeed((unsigned int)FIRE_TUNED_SPEED);

    generator.seed(static_cast<unsigned int>(time(NULL)));

    /*-----------------------------------------------------*\
    | Custom colours, coolest to hottest; black is always   |
    | added below them as the cold end                      |
    \*-----------------------------------------------------*/
    ui->custom_colors->SetColors({ToRGBColor(0, 0, 160), ToRGBColor(0, 200, 255), ToRGBColor(255, 255, 255)});
    ui->custom_colors->setVisible(palette == FIRE_PALETTE_CUSTOM);

    ui->style->setCurrentIndex(style);
    ui->palette->setCurrentIndex(palette);
    ui->intensity->setValue((int)(intensity * 100));
    ui->dim_share->setValue((int)(dim_share * 100));
    ui->dim_level->setValue((int)(dim_level * 100));

    UpdateSelectedStops();
}

Fire::~Fire()
{
    delete ui;
}

void Fire::changeEvent(QEvent *event)
{
    if(event->type() == QEvent::LanguageChange)
    {
        ui->retranslateUi(this);
        SetDynamicStrings();
    }
}

void Fire::SetDynamicStrings()
{
    EffectDetails.EffectName        = tr(UI_Name().c_str()).toStdString();
    EffectDetails.EffectDescription = tr("Flames rising from a glowing bed of coals").toStdString();
}

float Fire::Random(float min, float max)
{
    std::uniform_real_distribution<float> dist(min, max);
    return(dist(generator));
}

void Fire::InitState(FireZoneState& state, unsigned int cols, unsigned int rows)
{
    state.cols  = cols;
    state.rows  = rows;
    state.heat.assign(cols * rows, 0.0f);
    state.prev_heat.assign(cols * rows, 0.0f);
    state.burst.assign(cols, 0.0f);
    state.fuel.resize(cols);
    state.ember.resize(cols);

    for(unsigned int c = 0; c < cols; c++)
    {
        state.fuel[c]   = Random(0.3f, 0.8f);
        state.ember[c]  = Random(0.3f, 0.42f);
    }

    state.dim_target.resize(cols * rows);
    for(float& target : state.dim_target)
    {
        target = (Random(0.0f, 1.0f) < dim_share) ? dim_level : 1.0f;
    }
    state.dim_current = state.dim_target;
}

/*---------------------------------------------------------*\
| Fireplace: a dim coal bed in the bottom row; flames burst |
| out of the coals at random and travel upward row by row   |
\*---------------------------------------------------------*/
void Fire::StepFireplace(FireZoneState& state, float sp)
{
    const unsigned int cols   = state.cols;
    const unsigned int rows   = state.rows;
    const unsigned int bottom = rows - 1;
    std::vector<float>& h     = state.heat;

    /*-----------------------------------------------------*\
    | Coals and per-column liveliness wander slowly         |
    \*-----------------------------------------------------*/
    for(unsigned int c = 0; c < cols; c++)
    {
        state.fuel[c]  = std::clamp(state.fuel[c]  + Random(-0.05f,  0.05f)  * sp, 0.15f, 1.0f);
        state.ember[c] = std::clamp(state.ember[c] + Random(-0.015f, 0.015f) * sp, 0.25f, 0.45f);
    }

    /*-----------------------------------------------------*\
    | Flames launch out of the coals: a burst of heat in    |
    | the bottom row that fades quickly                     |
    \*-----------------------------------------------------*/
    for(unsigned int c = 0; c < cols; c++)
    {
        float p = 0.06f * sp * (0.5f + 0.9f * state.fuel[c]) * (0.6f + 0.8f * intensity);

        if(Random(0.0f, 1.0f) < p)
        {
            state.burst[c] = std::min(0.8f, state.burst[c] + Random(0.5f, 0.8f));
        }
        state.burst[c] *= std::pow(0.82f, sp);
        h[bottom * cols + c] = std::min(1.0f, state.ember[c] + state.burst[c]);
    }

    /*-----------------------------------------------------*\
    | Heat travels up one row at a time; top rows first, so |
    | each row reads the previous step's row below it       |
    \*-----------------------------------------------------*/
    float move = std::min(0.95f, 0.55f * sp);

    for(unsigned int r = 0; r < bottom; r++)
    {
        for(unsigned int c = 0; c < cols; c++)
        {
            const float* below  = &h[(r + 1) * cols];
            unsigned int left   = (c > 0) ? c - 1 : 0;
            unsigned int right  = std::min(c + 1, cols - 1);

            float src    = below[c] * 0.8f + (below[left] + below[right]) * 0.1f;
            float lift   = (0.9f + 0.12f * state.fuel[c]) * (0.92f + 0.15f * intensity) * Random(0.85f, 1.08f);
            float target = std::max(0.0f, src * lift - 0.02f);
            float& cell  = h[r * cols + c];

            cell += (target - cell) * move;
        }
    }
}

/*---------------------------------------------------------*\
| Blaze: random fuel in the bottom row, heat rises and      |
| cools faster towards the top                              |
\*---------------------------------------------------------*/
void Fire::StepBlaze(FireZoneState& state)
{
    const unsigned int cols   = state.cols;
    const unsigned int rows   = state.rows;
    const unsigned int bottom = rows - 1;
    std::vector<float>& h     = state.heat;

    for(unsigned int c = 0; c < cols; c++)
    {
        float base  = h[bottom * cols + c] * 0.6f;
        float spark = std::pow(Random(0.0f, 1.0f), 2.0f) * (0.6f + 0.5f * intensity);
        h[bottom * cols + c] = std::min(1.0f, base + spark);
    }

    for(unsigned int r = 0; r < bottom; r++)
    {
        for(unsigned int c = 0; c < cols; c++)
        {
            const float* below  = &h[(r + 1) * cols];
            unsigned int left   = (c > 0) ? c - 1 : 0;
            unsigned int right  = std::min(c + 1, cols - 1);

            float avg     = (below[c] * 2 + below[left] + below[right] + h[r * cols + c]) / 5;
            float cooling = Random(0.04f, 0.16f) * (1.25f - intensity) * (1 + (bottom - r) * 0.18f);

            h[r * cols + c] = std::max(0.0f, avg * 1.08f - cooling);
        }
    }
}

/*---------------------------------------------------------*\
| A few dimmed and bright cells swap places each second,    |
| fading over ~0.3 s, so the texture slowly shifts          |
\*---------------------------------------------------------*/
void Fire::StepDimmer(FireZoneState& state)
{
    const float swaps_per_second = 3.0f;

    if(Random(0.0f, 1.0f) < swaps_per_second / SIM_RATE)
    {
        std::vector<unsigned int> dimmed;
        std::vector<unsigned int> bright;

        for(unsigned int i = 0; i < state.dim_target.size(); i++)
        {
            (state.dim_target[i] < 1.0f ? dimmed : bright).push_back(i);
        }

        if(!dimmed.empty() && !bright.empty())
        {
            unsigned int a = dimmed[(unsigned int)Random(0.0f, (float)dimmed.size() - 0.001f)];
            unsigned int b = bright[(unsigned int)Random(0.0f, (float)bright.size() - 0.001f)];
            state.dim_target[a] = 1.0f;
            state.dim_target[b] = dim_level;
        }
    }

    for(unsigned int i = 0; i < state.dim_current.size(); i++)
    {
        state.dim_current[i] += (state.dim_target[i] - state.dim_current[i]) * 0.12f;
    }
}

void Fire::UpdateSelectedStops()
{
    std::vector<FireHeatStop> stops;

    if(palette == FIRE_PALETTE_CUSTOM)
    {
        /*-------------------------------------------------*\
        | Black at heat 0, then the user's colours spread   |
        | evenly from 0.12 (coals) to 1.0 (flame tips)      |
        \*-------------------------------------------------*/
        std::vector<RGBColor> colors = ui->custom_colors->Colors();

        stops.push_back({0.0f, ToRGBColor(0, 0, 0)});

        for(std::size_t i = 0; i < colors.size(); i++)
        {
            float heat = (colors.size() == 1) ? 1.0f : 0.12f + 0.88f * (float)i / (float)(colors.size() - 1);
            stops.push_back({heat, colors[i]});
        }
    }
    else
    {
        stops = palettes[std::clamp(palette, 0, (int)palettes.size() - 1)];
    }

    std::lock_guard<std::mutex> lock(palette_mutex);
    selected_stops = stops;
}

RGBColor Fire::HeatToColor(float heat)
{
    const std::vector<FireHeatStop>& stops = active_stops;

    if(stops.empty())
    {
        return(ToRGBColor(0, 0, 0));
    }

    heat = std::clamp(heat, 0.0f, 1.0f);

    for(std::size_t i = 1; i < stops.size(); i++)
    {
        if(heat <= stops[i].heat)
        {
            float t = (heat - stops[i - 1].heat) / (stops[i].heat - stops[i - 1].heat);
            return(ColorUtils::Interpolate(stops[i - 1].color, stops[i].color, t));
        }
    }

    return(stops.back().color);
}

RGBColor Fire::CellColor(FireZoneState& state, unsigned int col, unsigned int row)
{
    unsigned int idx   = row * state.cols + col;
    float        heat  = state.prev_heat[idx] + (state.heat[idx] - state.prev_heat[idx]) * blend;
    RGBColor     color = HeatToColor(heat);

    if(dim_share > 0.0f)
    {
        color = ColorUtils::apply_brightness(color, state.dim_current[idx]);
    }

    return(color);
}

void Fire::StepEffect(std::vector<ControllerZone*> controller_zones)
{
    /*-----------------------------------------------------*\
    | Advance by real elapsed time: the frame timer is not  |
    | exact on Windows (~15.6 ms sleep granularity), so     |
    | counting frames would make the motion stutter. The    |
    | simulation runs in fixed steps; frames in between     |
    | show a blend of the last two steps.                   |
    \*-----------------------------------------------------*/
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

    if(!clock_started)
    {
        last_time     = now;
        clock_started = true;
    }

    float elapsed = std::chrono::duration<float>(now - last_time).count();
    last_time     = now;

    /*-----------------------------------------------------*\
    | The speed slider scales time itself, for both styles: |
    | the flame shape is tuned at FIRE_TUNED_SPEED (130)    |
    | and other speeds run the same fire faster or slower.  |
    \*-----------------------------------------------------*/
    sim_time     += std::min(elapsed, 0.25f) * (float)Speed / FIRE_TUNED_SPEED;

    int steps = (int)(sim_time * SIM_RATE);
    sim_time -= steps / SIM_RATE;
    blend     = sim_time * SIM_RATE;

    float sp  = FIRE_TUNED_SPEED / 100.0f;

    {
        std::lock_guard<std::mutex> lock(palette_mutex);
        active_stops = selected_stops;
    }

    /*-----------------------------------------------------*\
    | Settings and zone changes only request a reset; the   |
    | state is touched on the effect thread alone           |
    \*-----------------------------------------------------*/
    if(reset_requested.exchange(false))
    {
        states.clear();
    }

    for(ControllerZone* controller_zone : controller_zones)
    {
        zone_type    ZT       = controller_zone->type();
        bool         matrix   = (ZT == ZONE_TYPE_MATRIX) || (ZT == ZONE_TYPE_MATRIX_LOOP_X) || (ZT == ZONE_TYPE_MATRIX_LOOP_Y);
        unsigned int cols     = matrix ? controller_zone->matrix_map_width()  : controller_zone->leds_count();
        unsigned int rows     = matrix ? controller_zone->matrix_map_height() : FIRE_LINEAR_ROWS;

        if(cols == 0 || rows == 0)
        {
            continue;
        }

        FireZoneState& state = states[controller_zone];

        if(state.cols != cols || state.rows != rows)
        {
            InitState(state, cols, rows);
        }

        for(int s = 0; s < steps; s++)
        {
            state.prev_heat = state.heat;

            if(style == 1)
            {
                StepBlaze(state);
            }
            else
            {
                StepFireplace(state, sp);
            }

            if(dim_share > 0.0f)
            {
                StepDimmer(state);
            }
        }

        if(matrix)
        {
            const unsigned int* map = controller_zone->map();

            for(unsigned int row = 0; row < rows; row++)
            {
                for(unsigned int col = 0; col < cols; col++)
                {
                    controller_zone->SetLED(map[row * cols + col], CellColor(state, col, row), Brightness, Temperature, Tint);
                }
            }
        }
        else
        {
            unsigned int row = std::min((unsigned int)FIRE_LINEAR_ROW, rows - 1);

            for(unsigned int col = 0; col < cols; col++)
            {
                controller_zone->SetLED(col, CellColor(state, col, row), Brightness, Temperature, Tint);
            }
        }
    }
}

void Fire::OnControllerZonesListChanged(std::vector<ControllerZone*>)
{
    reset_requested = true;
}

void Fire::LoadCustomSettings(json settings)
{
    if(settings.contains("style"))      style       = settings["style"];
    if(settings.contains("palette"))    palette     = settings["palette"];
    if(settings.contains("intensity"))  intensity   = settings["intensity"];
    if(settings.contains("dim_share"))  dim_share   = settings["dim_share"];
    if(settings.contains("dim_level"))  dim_level   = settings["dim_level"];

    if(settings.contains("custom_colors"))
    {
        ui->custom_colors->SetColors(settings["custom_colors"].get<std::vector<RGBColor>>());
    }

    ui->style->setCurrentIndex(style);
    ui->palette->setCurrentIndex(palette);
    ui->intensity->setValue((int)std::lround(intensity * 100));
    ui->dim_share->setValue((int)std::lround(dim_share * 100));
    ui->dim_level->setValue((int)std::lround(dim_level * 100));
    ui->custom_colors->setVisible(palette == FIRE_PALETTE_CUSTOM);

    UpdateSelectedStops();

    reset_requested = true;
}

json Fire::SaveCustomSettings()
{
    json settings;

    settings["style"]       = style;
    settings["palette"]     = palette;
    settings["intensity"]   = intensity;
    settings["dim_share"]   = dim_share;
    settings["dim_level"]   = dim_level;
    settings["custom_colors"] = ui->custom_colors->Colors();

    return(settings);
}

void Fire::on_style_currentIndexChanged(int value)
{
    style = value;
    reset_requested = true;
}

void Fire::on_palette_currentIndexChanged(int value)
{
    palette = value;
    ui->custom_colors->setVisible(palette == FIRE_PALETTE_CUSTOM);
    UpdateSelectedStops();
}

void Fire::on_custom_colors_ColorsChanged()
{
    UpdateSelectedStops();
}

void Fire::on_intensity_valueChanged(int value)
{
    intensity = value / 100.0f;
}

void Fire::on_dim_share_valueChanged(int value)
{
    dim_share = value / 100.0f;
    reset_requested = true;
}

void Fire::on_dim_level_valueChanged(int value)
{
    dim_level = value / 100.0f;
    reset_requested = true;
}
