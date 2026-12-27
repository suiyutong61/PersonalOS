#pragma once

#include <QString>

#define POSE_VERSION_STR_IMPL(x) #x
#define POSE_VERSION_STR(x) POSE_VERSION_STR_IMPL(x)

namespace PoseVersion {

inline QString number()
{
    return QStringLiteral(POSE_VERSION_STR(POSE_VERSION_MAJOR)
                          "." POSE_VERSION_STR(POSE_VERSION_MINOR));
}

inline QString display()
{
    return QStringLiteral("v") + number();
}

inline QString userAgent()
{
    return QStringLiteral("POSE/") + number();
}

} // namespace PoseVersion
