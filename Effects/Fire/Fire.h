/*---------------------------------------------------------*\
| Fire.h                                                    |
|                                                           |
|   OpenRGB Effects Plugin Fire Effect                      |
|                                                           |
|   This file is part of the OpenRGB Effects Plugin project |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#pragma once

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <random>
#include <vector>
#include <QWidget>
#include <QEvent>
#include "RGBEffect.h"
#include "EffectRegisterer.h"
#include "ui_Fire.h"

namespace Ui {
class Fire;
}

struct FireHeatStop
{
    float       heat;       /* 0..1 */
    RGBColor    color;
};

/*---------------------------------------------------------*\
| Simulation state for one zone: a heat grid (row 0 = top), |
| per-column fuel/coal glow/burst, and per-cell dim factors |
\*---------------------------------------------------------*/
struct FireZoneState
{
    unsigned int        cols = 0;
    unsigned int        rows = 0;
    std::vector<float>  heat;
    std::vector<float>  prev_heat;      /* heat before the last step, for interpolation */
    std::vector<float>  fuel;
    std::vector<float>  ember;
    std::vector<float>  burst;
    std::vector<float>  dim_target;
    std::vector<float>  dim_current;
};

class Fire : public RGBEffect
{
    Q_OBJECT

public:
    explicit Fire(QWidget *parent = nullptr);
    ~Fire();

    EFFECT_REGISTERER(ClassName(), UI_Name(), CAT_SPECIAL, [](){return new Fire;});

    static std::string const ClassName() {return "Fire";}
    static std::string const UI_Name() { return QT_TR_NOOP("Fire"); }

    void StepEffect(std::vector<ControllerZone*>) override;
    void OnControllerZonesListChanged(std::vector<ControllerZone*>) override;
    void LoadCustomSettings(json) override;
    json SaveCustomSettings() override;

private slots:
    void changeEvent(QEvent *event) override;
    void on_style_currentIndexChanged(int);
    void on_palette_currentIndexChanged(int);
    void on_intensity_valueChanged(int);
    void on_dim_share_valueChanged(int);
    void on_dim_level_valueChanged(int);
    void on_custom_colors_ColorsChanged();

private:
    Ui::Fire*                           ui;

    /*-----------------------------------------------------*\
    | Settings (defaults = the tuned green-blue fireplace)  |
    \*-----------------------------------------------------*/
    int                                 style       = 0;    /* 0 = fireplace, 1 = blaze */
    int                                 palette     = 0;    /* index into palettes      */
    float                               intensity   = 0.6f;
    float                               dim_share   = 0.3f;
    float                               dim_level   = 0.25f;

    /*-----------------------------------------------------*\
    | The simulation runs at a fixed 30 steps per second,   |
    | independent of the effect FPS                         |
    \*-----------------------------------------------------*/
    static constexpr float              SIM_RATE    = 30.0f;
    float                               sim_time    = 0.0f;     /* seconds not yet simulated  */
    float                               blend       = 0.0f;     /* 0..1 between prev and heat */
    bool                                clock_started = false;
    std::chrono::steady_clock::time_point last_time;

    std::map<ControllerZone*, FireZoneState> states;
    std::atomic<bool>                   reset_requested{false};
    std::mt19937                        generator;

    static const std::vector<std::vector<FireHeatStop>> palettes;

    /*-----------------------------------------------------*\
    | Palette in use: written on the UI thread, copied to   |
    | active_stops on the effect thread each frame          |
    \*-----------------------------------------------------*/
    std::mutex                          palette_mutex;
    std::vector<FireHeatStop>           selected_stops;
    std::vector<FireHeatStop>           active_stops;

    void        UpdateSelectedStops();

    void        SetDynamicStrings();
    float       Random(float min, float max);
    void        InitState(FireZoneState& state, unsigned int cols, unsigned int rows);
    void        StepFireplace(FireZoneState& state, float speed);
    void        StepBlaze(FireZoneState& state);
    void        StepDimmer(FireZoneState& state);
    RGBColor    HeatToColor(float heat);
    RGBColor    CellColor(FireZoneState& state, unsigned int col, unsigned int row);
};
