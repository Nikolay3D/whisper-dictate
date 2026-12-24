#pragma once

#include <QString>

inline QString timedTextPath(const QString &textPath)
{
    if(textPath.isEmpty())return {};
    const QString suffix=QStringLiteral(".txt");
    const auto baseSize=textPath.endsWith(suffix,Qt::CaseInsensitive)
        ? textPath.size()-suffix.size():textPath.size();
    return textPath.left(baseSize)+QStringLiteral(".timed.txt");
}
