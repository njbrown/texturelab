#pragma once

// The OpenGL context format every TextureLab context starts from.
//
// All contexts share with Qt's global share context, and GLX/WGL refuse to
// share between contexts that use different reset strategies, so they all
// ask for the same one: reset notification (GL_ARB_robustness, spec §B6).
// After a GPU reset (a shader that ran too long, a driver crash) GL calls
// then fail and glGetGraphicsResetStatus reports it, instead of the process
// going down. Drivers without the extension ignore the option.

#include <QSurfaceFormat>

namespace glformat {

// Add the reset strategy to a format built elsewhere (a widget's MSAA
// format, say).
inline QSurfaceFormat robust(QSurfaceFormat format)
{
    format.setOption(QSurfaceFormat::ResetNotification);
    return format;
}

// 3.2 core with reset notification: the application default.
inline QSurfaceFormat core32()
{
    QSurfaceFormat format;
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(3, 2);
    return robust(format);
}

} // namespace glformat
