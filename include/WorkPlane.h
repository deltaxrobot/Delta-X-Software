#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QPointF>
#include <cmath>

// Robot-space plane z = a*x + b*y + c, with the accessible normal facing +Z.
// Absence preserves legacy XY-only mappings; malformed profiles never become valid Z poses.
namespace WorkPlane {
inline bool read(const QJsonObject& mapping, double& a, double& b, double& c) {
    const auto p=mapping.value("plane").toArray();
    if(p.size()!=3) return false;
    for(const auto& v:p) if(!v.isDouble() || !std::isfinite(v.toDouble())) return false;
    a=p[0].toDouble(); b=p[1].toDouble(); c=p[2].toDouble();
    return 1/std::hypot(std::hypot(a,b),1.) >= .1;
}
inline bool pose(const QJsonObject& mapping, QPointF xy, double& z, double& nx, double& ny, double& nz) {
    double a,b,c; if(!read(mapping,a,b,c)) return false;
    z=a*xy.x()+b*xy.y()+c;
    const double length=std::hypot(std::hypot(a,b),1.);
    nx=-a/length; ny=-b/length; nz=1/length;
    return std::isfinite(z);
}
}
