#pragma once

#include <QString>

namespace GScriptCompletionGuides {

struct Guide
{
    QString keyword;
    QString closing;
    QString description;
    QString example;

    QString templateItem() const
    {
        return closing.isEmpty() ? keyword + QStringLiteral("()")
                                 : keyword + QStringLiteral(" … ") + closing;
    }
    QString exampleItem() const { return keyword + QStringLiteral(" · Insert example"); }
};

inline const Guide guides[] = {
        {QStringLiteral("WHILE"), QStringLiteral("ENDWHILE"),
         QStringLiteral("Repeat while a condition is true"),
         QStringLiteral("#Example.Count = 0\nWHILE #Example.Count < 3\n"
                        "    #Example.Count = #Example.Count + 1\nENDWHILE")},
        {QStringLiteral("IF"), QStringLiteral("ENDIF"),
         QStringLiteral("Run when a condition is true"),
         QStringLiteral("#Example.Count = 1\nIF #Example.Count > 0\n"
                        "    logMessage(\"Part found\")\nENDIF")},
        {QStringLiteral("FOR"), QStringLiteral("ENDFOR"),
         QStringLiteral("Repeat over a range"),
         QStringLiteral("FOR #Example.Index = 1 TO 3\n    logMessage(#Example.Index)\nENDFOR")},
        {QStringLiteral("claimObject"), {},
         QStringLiteral("Reserve one tracked object"),
         QStringLiteral("claimObject(0, #Target, \"robot0\", 0, 100, 0, 100)")},
};

inline const Guide* find(const QString& keyword)
{
    for (const auto& guide : guides) {
        if (guide.keyword.compare(keyword, Qt::CaseInsensitive) == 0)
            return &guide;
    }
    return nullptr;
}

} // namespace GScriptCompletionGuides
