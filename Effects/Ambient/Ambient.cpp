/*---------------------------------------------------------*\
| Ambient.cpp                                               |
|                                                           |
|   OpenRGB Effects Plugin Ambient Effect                   |
|                                                           |
|   This file is part of the OpenRGB Effects Plugin project |
|   SPDX-License-Identifier: GPL-2.0-or-later               |
\*---------------------------------------------------------*/

#include "Ambient.h"
#include <QDebug>
#include "ColorUtils.h"
#include "OpenRGBEffectSettings.h"
#include "QtScreenCapturer.h"

#ifdef __linux__
#include "WaylandScreenCapturer.h"
#elif _WIN32
#include "WindowsScreenCapturer.h"
#endif

REGISTER_EFFECT(Ambient);

Ambient::Ambient(QWidget *parent) :
    RGBEffect(parent),
    ui(new Ui::Ambient)
{
    ui->setupUi(this);

    SetDynamicStrings();
    EffectDetails.EffectClassName   = ClassName();
    EffectDetails.HasCustomSettings = true;
    EffectDetails.SupportsRandom = false;

    ui->select_screen->hide();
    ui->crop_frame->hide();

#ifdef __linux__
    bool isWayland = qgetenv("XDG_SESSION_TYPE") == "wayland";

    if(isWayland)
    {
        capturer = new WaylandScreenCapturer();

        ui->select_rectangle->hide();
        ui->screen_label->hide();
        ui->screen->hide();        
        ui->select_screen->show();
    }
#elif _WIN32
    capturer = new WindowsScreenCapturer();
#endif

    if(capturer == nullptr)
    {
        capturer = new QtScreenCapturer();
    }

    int initial_fps = OpenRGBEffectSettings::globalSettings.fpscapture;
    if(initial_fps <= 0 || initial_fps > 60)
    {
        initial_fps = 30;
    }
    ui->framerate->setValue(initial_fps);
    capturer->SetFrameRate(initial_fps);

    ui->downsample_width->setValue(downsample_width);
    ui->downsample_height->setValue(downsample_height);
    capturer->SetDownsampleSize(downsample_width, downsample_height);

    rectangle_selector_overlay = new RectangleSelectorOverlay(this);

    connect(rectangle_selector_overlay, &RectangleSelectorOverlay::SelectionUpdated, [=](QRect rect){
        ui->left->setValue(rect.left());
        ui->top->setValue(rect.top());
        ui->width->setValue(rect.width());
        ui->height->setValue(rect.height());
    });

    QList<QScreen*> screens = QGuiApplication::screens();

    for(QScreen* screen: screens)
    {
        ui->screen->addItem(screen->name());
    }

    connect(capturer, &ScreenCapturer::OnImage, [this](const QImage& img){
        if(!img.isNull())
        {
            if(!custom_downsample_set && img.width() > 0 && img.height() > 0)
            {
                custom_downsample_set = true;
                QSize targetSize = QSize(img.width(), img.height()).scaled(160, 160, Qt::KeepAspectRatio);
                downsample_width = targetSize.width();
                downsample_height = targetSize.height();
                QMetaObject::invokeMethod(this, [this]()
                {
                    ui->downsample_width->setValue(downsample_width);
                    ui->downsample_height->setValue(downsample_height);
                }, Qt::QueuedConnection);
                capturer->SetDownsampleSize(downsample_width, downsample_height);
            }

            lock.lock();

            if(crop_stream)
            {
                QImage cropped = img.copy(QRect(left,top,width,height));
                if(cropped.width() > (int)downsample_width || cropped.height() > (int)downsample_height)
                {
                    image = cropped.scaled(downsample_width, downsample_height, Qt::KeepAspectRatio, Qt::FastTransformation);
                }
                else
                {
                    image = std::move(cropped);
                }
            }
            else
            {
                if(img.width() > (int)downsample_width || img.height() > (int)downsample_height)
                {
                    image = img.scaled(downsample_width, downsample_height, Qt::KeepAspectRatio, Qt::FastTransformation);
                }
                else
                {
                    image = img;
                }
            }

            lock.unlock();
        }
    });

    connect(capturer, &ScreenCapturer::OnError, [&](const ScreenCapturerError& err, const QString& message){
        qDebug() << "ScreenCapturer::OnError" << err << message;
    });

    capturer->SetScreen(0);

    connect(capturer, &ScreenCapturer::OnRestoreTokenProvided,[&](const QString token){
        qDebug() << "[Ambient] capturer provided a restore token";
        restore_token = token;
    });
}

Ambient::~Ambient()
{
    capturer->Stop();
    delete capturer;
    delete rectangle_selector_overlay;
    delete ui;
}

void Ambient::changeEvent(QEvent *event)
{
    if(event->type() == QEvent::LanguageChange)
    {
        ui->retranslateUi(this);
        SetDynamicStrings();
    }
}

void Ambient::SetDynamicStrings()
{
    EffectDetails.EffectName        = tr(UI_Name().c_str()).toStdString();
    EffectDetails.EffectDescription = tr("Takes a portion of the screen and reflect it to your devices").toStdString();
    ui->mode->clear();
    ui->mode->addItems({
                           tr("Scaled average"),
                           tr("Screen copy"),
                       });
}

void Ambient::EffectState(const bool state)
{
    EffectEnabled = state;

    if(state)
    {
        qDebug() << "[Ambient] Start capturer";
        capturer->Start();
    }
    else
    {
        capturer->Stop();
    }
}

void Ambient::StepEffect(std::vector<ControllerZone*> controller_zones)
{
    if(controller_zones.empty())
    {
        return;
    }

    if(width == 0 || height == 0)
    {
        for(ControllerZone* controller_zone : controller_zones)
        {
            controller_zone->SetAllZoneLEDs(0, Brightness, Temperature, Tint);
        }

        return;
    }

    if(image.isNull())
    {
        return;
    }

    lock.lock();

    switch (mode) {

    case SCALED_AVERAGE:
    {
        QImage scaled_internal = image.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        RGBColor color = ColorUtils::fromQColor(scaled_internal.pixelColor(0,0));

        for(ControllerZone* controller_zone : controller_zones)
        {
            RGBColor previous_color = controller_zone->GetLED(0);
            RGBColor smoothed = Smooth(previous_color, color);
            controller_zone->SetAllZoneLEDs(smoothed, Brightness, Temperature, Tint);
        }

        break;
    }

    case SCREEN_COPY:
    {
        for(ControllerZone* controller_zone : controller_zones)
        {
            unsigned int leds_count = controller_zone->leds_count();
            bool reverse = controller_zone->reverse;

            if((controller_zone->type() == ZONE_TYPE_SINGLE)
            || (controller_zone->type() == ZONE_TYPE_LINEAR)
            || (controller_zone->type() == ZONE_TYPE_LINEAR_LOOP))
            {
                unsigned int            width   = controller_zone->leds_count();
                unsigned int            height  = 1;

                QImage scaled = image.scaled(width, height);

                for(unsigned int i = 0; i < width; i++)
                {
                    QColor color = scaled.pixelColor(reverse ? leds_count - i - 1 : i, 0);
                    RGBColor previous_color = controller_zone->GetLED(i);

                    controller_zone->SetLED(i, Smooth(previous_color, ColorUtils::fromQColor(color)), Brightness, Temperature, Tint);
                }

            }
            else if((controller_zone->type() == ZONE_TYPE_MATRIX)
                 || (controller_zone->type() == ZONE_TYPE_MATRIX_LOOP_X)
                 || (controller_zone->type() == ZONE_TYPE_MATRIX_LOOP_Y))
            {
                unsigned int            width   = controller_zone->matrix_map_width();
                unsigned int            height  = controller_zone->matrix_map_height();
                const unsigned int *    map     = controller_zone->map();

                QImage scaled = image.scaled(width, height);            

                for(unsigned int h = 0; h < height; h++)
                {
                    for(unsigned int w = 0; w <  width; w++)
                    {
                        QColor color = scaled.pixelColor(reverse ? width - w - 1: w, h);

                        unsigned int led_num = map[h * width + w];

                        if(led_num == 0xFFFFFFFF)
                        {
                            continue;
                        }

                        RGBColor previous_color = controller_zone->GetLED(led_num);

                        controller_zone->SetLED(led_num, Smooth(previous_color, ColorUtils::fromQColor(color)), Brightness, Temperature, Tint);
                    }
                }
            }
        }

        break;
    }
    }

    lock.unlock();
}

RGBColor Ambient::Smooth(const RGBColor& previous_color, RGBColor color)
{
    if(color != previous_color)
    {
        return ColorUtils::Interpolate(previous_color, color, 0.01 * (100 - smoothness));
    }

    return color;
}

void Ambient::LoadCustomSettings(json settings)
{
    if(settings.contains("left"))           ui->left->setValue(settings["left"]);
    if(settings.contains("top"))            ui->top->setValue(settings["top"]);
    if(settings.contains("width"))          ui->width->setValue(settings["width"]);
    if(settings.contains("height"))         ui->height->setValue(settings["height"]);
    if(settings.contains("mode"))           ui->mode->setCurrentIndex(settings["mode"]);
    if(settings.contains("screen_index"))   ui->screen->setCurrentIndex(settings["screen_index"]);
    if(settings.contains("smoothness"))     ui->smoothness->setValue(settings["smoothness"]);
    if(settings.contains("framerate"))      ui->framerate->setValue(settings["framerate"]);
    if(settings.contains("crop_stream"))    ui->crop_stream->setChecked(settings["crop_stream"]);
    if(settings.contains("downsample_width"))
    {
        ui->downsample_width->setValue(settings["downsample_width"]);
        custom_downsample_set = true;
    }
    if(settings.contains("downsample_height"))
    {
        ui->downsample_height->setValue(settings["downsample_height"]);
        custom_downsample_set = true;
    }

    if(settings.contains("restore_token"))
    {
        restore_token = QString::fromStdString(settings["restore_token"]);
        capturer->SetToken(restore_token);
    }
}

json Ambient::SaveCustomSettings()
{
    json settings;

    settings["left"]              = left;
    settings["top"]               = top;
    settings["height"]            = height;
    settings["width"]             = width;
    settings["mode"]              = mode;
    settings["screen_index"]      = screen_index;
    settings["smoothness"]        = smoothness;
    settings["framerate"]         = framerate;
    settings["downsample_width"]  = downsample_width;
    settings["downsample_height"] = downsample_height;
    settings["restore_token"]     = restore_token.toStdString();
    settings["crop_stream"]       = crop_stream;

    return settings;
}

void Ambient::on_left_valueChanged(int value)
{
    left = value;   
}

void Ambient::on_top_valueChanged(int value)
{
    top = value;
}

void Ambient::on_width_valueChanged(int value)
{
    width = value;
}

void Ambient::on_height_valueChanged(int value)
{
    height = value;
}

void Ambient::on_mode_currentIndexChanged(int value)
{
    mode = static_cast<AmbientMode>(value);
}

void Ambient::on_screen_currentIndexChanged(int value)
{
    screen_index = value;
    capturer->SetScreen(screen_index);
}

void Ambient::on_select_rectangle_clicked()
{
    rectangle_selector_overlay->StartSelection(screen_index);
}

void Ambient::on_select_screen_clicked()
{
    capturer->Init("", EffectEnabled);
}

void Ambient::on_smoothness_valueChanged(int value)
{
    smoothness = value;
}

void Ambient::on_framerate_valueChanged(int value)
{
    framerate = value;
    capturer->SetFrameRate(framerate);
}

void Ambient::on_crop_stream_stateChanged(int value)
{
    crop_stream = value;
    ui->crop_frame->setVisible(value);
}

void Ambient::on_downsample_width_valueChanged(int value)
{
    downsample_width = value;
    custom_downsample_set = true;
    capturer->SetDownsampleSize(downsample_width, downsample_height);
}

void Ambient::on_downsample_height_valueChanged(int value)
{
    downsample_height = value;
    custom_downsample_set = true;
    capturer->SetDownsampleSize(downsample_width, downsample_height);
}
