#ifndef GSCRIPTFORMATTER_H
#define GSCRIPTFORMATTER_H

#include <QString>

// What "Format code" did to one program text. No editor or device state.
struct GScriptFormatResult
{
    enum class Status
    {
        Formatted,
        TooManyLines,
        TooLarge
    };

    Status status = Status::Formatted;
    QString text;          // The formatted program. Empty unless status is Formatted.
    int numberedLines = 0; // Statements that received an N number.
    int controlLines = 0;  // Block and subprogram lines that stay without a number.
    int updatedJumps = 0;  // GOTO targets rewritten to the new numbers.
};

// Cleans the whitespace of a G-Script program, numbers its statements
// N0, N5, N10... and keeps every GOTO pointing at the statement it pointed at.
class GScriptFormatter final
{
public:
    static constexpr int MaxLines = 4000;
    static constexpr int MaxCharacters = 1000000;
    static constexpr int LineStep = 5;

    static GScriptFormatResult format(const QString& source);

private:
    GScriptFormatter() = delete;
};

#endif // GSCRIPTFORMATTER_H
