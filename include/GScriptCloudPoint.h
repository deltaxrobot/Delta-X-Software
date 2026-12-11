#ifndef GSCRIPT_CLOUD_POINT_H
#define GSCRIPT_CLOUD_POINT_H

#include <QString>
#include <QStringList>

#include <memory>

class CloudPointMapper;

// The #cloudPoint... functions of G-Script. They work on the cloud point
// mapping of the running project. Each call that changes the mapping saves it
// to the project variable CloudMapping.
class GScriptCloudPoint
{
public:
    GScriptCloudPoint();
    ~GScriptCloudPoint();

    // Evaluates function `name` (lower case) for `project`. `values` holds the
    // evaluated arguments, padded with two "0"; `supplied` is how many
    // arguments the program wrote. Coordinate functions take an interpolation
    // method as their optional last argument: 0 linear, 1 bilinear (default),
    // 2 cubic, 3 radial, 4 kriging. Returns NULL_NUMBER for any other name.
    float evaluate(const QString& project, const QString& name, const QStringList& values,
                   int supplied);

    // The mapping of `project`. When the project changes, the mapping is
    // cleared and the project's saved mapping is loaded.
    CloudPointMapper* mapper(const QString& project);

private:
    float transform(const QString& project, const QStringList& values, int supplied, int part);
    float point(const QString& project, int index, int part);
    void save(const QString& project);

    std::unique_ptr<CloudPointMapper> m_mapper;
    QString m_project;
};

#endif
