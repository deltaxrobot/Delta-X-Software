#include "WorkcellView3D.h"
#include "WorkcellScene.h"
#include "WorkcellProjection.h"
#include <QDataStream>
#include <QFile>
#include <QJsonArray>
#include <QQuaternion>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace
{
using Vec = QVector3D;
using Quad = std::array<Vec, 4>;
constexpr double tau = 6.283185307179586;
constexpr float toolLength = 14;
constexpr float deltaX2VacuumToolLength = 31; // From the moving platform to the cup lip.
const QColor alloy("#c8d4db"), dark("#364957"), rubber("#344d55"), red("#ea6149"), cyan("#4bc5c6"),
    bolt("#657e8f"), partColor("#ffc369");
struct Mount
{
    Vec origin, x, y, vertical{0,0,1};
    explicit Mount(const QJsonObject& m)
    {
        const double a = qDegreesToRadians(m["angle"].toDouble());
        origin = Vec(m["x"].toDouble(), m["y"].toDouble(), 0);
        x = Vec(std::cos(a), std::sin(a), 0);
        y = Vec(-x.y(), x.x(), 0);
        pitch(m["pitch"].toDouble());
    }
    void pitch(double degrees) {
        const auto rad=qDegreesToRadians(degrees);
        const auto axis=x;
        x=axis*cos(rad)+Vec(0,0,sin(rad));
        vertical=Vec::crossProduct(x,y);
    }
    Vec at(double a, double b, double z) const
    {
        return origin + x * a + y * b + vertical*z;
    }
};

// Shared depth and device buffers give picking the same occlusion as the visible geometry.
struct Mesh
{
    QImage& frame;
    QImage& devices;
    QVector<float>& depth;
    Vec right, up, toward, center;
    float scale;
    uchar id = 0, selected = 0;
    Vec project(Vec p) const
    {
        p -= center;
        return {frame.width() * .5f + scale * Vec::dotProduct(p, right),
                frame.height() * .5f - scale * Vec::dotProduct(p, up), Vec::dotProduct(p, toward)};
    }
    void pixel(int x, int y, float z, QRgb color)
    {
        int offset = y * frame.width() + x;
        if (z < depth[offset])
            return;
        depth[offset] = z;
        reinterpret_cast<QRgb*>(frame.scanLine(y))[x] = color;
        devices.scanLine(y)[x] = id;
    }
    QRgb shade(const Vec& normal, QColor material) const
    {
        const Vec light(-.32f, -.45f, .83f);
        // Both sides of open surfaces are visible.
        const float sign = Vec::dotProduct(normal, toward) < 0 ? -1.f : 1.f;
        double brightness = .65 + .37 * std::max(0.f, sign * Vec::dotProduct(normal, light));
        if (id && id == selected)
            brightness += .09;
        return qRgb(qMin(255, int(material.red() * brightness)),
                    qMin(255, int(material.green() * brightness)),
                    qMin(255, int(material.blue() * brightness)));
    }
    void triangle(Vec a, Vec b, Vec c, QColor material)
    {
        const auto normal = Vec::crossProduct(b - a, c - a).normalized();
        rasterize(project(a), project(b), project(c), shade(normal, material));
    }
    void rasterize(const Vec& a, const Vec& b, const Vec& c, QRgb color)
    {
        const float bx = b.x() - a.x(), by = b.y() - a.y(), cx = c.x() - a.x(), cy = c.y() - a.y();
        const float det = bx * cy - by * cx;
        if (std::abs(det) < .001f)
            return;
        int left = qMax(0, int(std::floor(std::min({a.x(), b.x(), c.x()}))));
        int end = qMin(frame.width() - 1, int(std::ceil(std::max({a.x(), b.x(), c.x()}))));
        int top = qMax(0, int(std::floor(std::min({a.y(), b.y(), c.y()}))));
        int bottom = qMin(frame.height() - 1, int(std::ceil(std::max({a.y(), b.y(), c.y()}))));
        const float du = cy / det, dv = -by / det;
        for (int y = top; y <= bottom; ++y)
        {
            float u = ((left + .5f - a.x()) * cy - (y + .5f - a.y()) * cx) / det;
            float v = (bx * (y + .5f - a.y()) - by * (left + .5f - a.x())) / det;
            for (int x = left; x <= end; ++x, u += du, v += dv)
                if (u >= -.0001f && v >= -.0001f && u + v <= 1.0001f)
                    pixel(x, y, a.z() + u * (b.z() - a.z()) + v * (c.z() - a.z()), color);
        }
    }
    void quad(Vec a, Vec b, Vec c, Vec d, QColor color)
    {
        triangle(a, b, c, color);
        triangle(a, c, d, color);
    }
    void line(Vec a, Vec b, QColor color, bool dashed = false)
    {
        a = project(a);
        b = project(b);
        const auto delta = b - a;
        float first = 0, last = 1;
        const auto clip = [&](float start, float step, float limit) {
            if (step == 0) return start >= -.5f && start < limit - .5f;
            const float near = (-.5f - start) / step;
            const float far = (limit - .5f - start) / step;
            first = std::max(first, qMin(near, far));
            last = std::min(last, qMax(near, far));
            return first <= last;
        };
        if (!clip(a.x(), delta.x(), frame.width()) || !clip(a.y(), delta.y(), frame.height()))
            return;
        const int steps = qMax(1, qCeil(std::max(std::abs(delta.x()), std::abs(delta.y()))));
        for (int i = qFloor(first * steps); i <= qCeil(last * steps); ++i)
        {
            if (dashed && (i / 5) % 2)
                continue;
            Vec point = a + delta * (float(i) / steps);
            int x = qRound(point.x()), y = qRound(point.y());
            if (x >= 0 && x < frame.width() && y >= 0 && y < frame.height())
                pixel(x, y, point.z() + .12f, color.rgb());
        }
    }
    void box(const Mount& m, Vec pos, Vec size, QColor color)
    {
        Vec p[8];
        for (int i = 0; i < 8; ++i)
            p[i] = m.at(pos.x() + ((i & 1) ? .5 : -.5) * size.x(),
                        pos.y() + ((i & 2) ? .5 : -.5) * size.y(),
                        pos.z() + ((i & 4) ? .5 : -.5) * size.z());
        for (const auto f : {std::array<int, 4>{0, 1, 3, 2},
                             {4, 5, 7, 6},
                             {0, 1, 5, 4},
                             {2, 3, 7, 6},
                             {0, 2, 6, 4},
                             {1, 3, 7, 5}})
            quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], color);
    }
    void rod(Vec a, Vec b, double radius, QColor color, int sides = 10)
    {
        const auto axis = (b - a).normalized();
        const auto u =
            Vec::crossProduct(axis, std::abs(axis.z()) < .85 ? Vec(0, 0, 1) : Vec(0, 1, 0))
                .normalized() *
            radius;
        const auto v = Vec::crossProduct(axis, u);
        Vec previous = u;
        for (int i = 1; i <= sides; ++i)
        {
            const double angle = tau * i / sides;
            Vec next = u * std::cos(angle) + v * std::sin(angle);
            quad(a + previous, b + previous, b + next, a + next, color);
            triangle(a, a + previous, a + next, color);
            triangle(b, b + previous, b + next, color);
            previous = next;
        }
    }
};
void conveyor(Mesh& mesh, const Mount& m, const QJsonObject& device, double travel)
{
    const float l = device["length"].toDouble(), w = device["width"].toDouble();
    constexpr float floor = -WorkcellScene::FloorDrop - 4;
    for (float x : {-.36f * l, .36f * l})
        for (float y : {-.43f * w, .43f * w})
        {
            mesh.box(m, {x, y, (floor - 12) / 2}, {8, 8, -12 - floor}, alloy);
            mesh.box(m, {x, y, floor + 2}, {14, 14, 4}, dark);
        }
    mesh.box(m, {0, 0, -11}, {l, w, 14}, rubber);
    for (float y : {-.5f * w, .5f * w})
    {
        mesh.box(m, {0, y, -13}, {l + 4, 4, 15}, alloy);
        mesh.box(m, {0, y, -13}, {l - 2, 4.4f, 3}, bolt);
    }
    for (float x : {-.5f * l, .5f * l})
        mesh.rod(m.at(x, -w / 2 - 2, -12), m.at(x, w / 2 + 2, -12), 8, bolt);
    const double phase = travel - 32 * std::floor(travel / 32);
    for (double x = -l / 2 + phase; x < l / 2; x += 32)
        mesh.quad(m.at(x, -w * .46, -3.9), m.at(x, w * .46, -3.9), m.at(x + .8, w * .46, -3.9),
                  m.at(x + .8, -w * .46, -3.9), QColor("#678083"));
}
void camera(Mesh& mesh, const Mount& m, const QJsonObject& device, const QJsonObject& layout)
{
    const float h = device["height"].toDouble(WorkcellScene::CameraHeight);
    const float side = 65, floor = -WorkcellScene::FloorDrop - 4;
    mesh.box(m, {0, side, floor + 2}, {24, 24, 4}, dark);
    mesh.box(m, {0, side, (floor + h + 12) / 2}, {6, 6, h + 12 - floor}, bolt);
    mesh.box(m, {0, side / 2, h + 12}, {8, side + 6, 6}, alloy);
    Mount head=m;
    head.origin=m.at(0,0,h);
    head.pitch(device["tilt"].toDouble());
    mesh.box(head,{0,0,10},{25,23,18},dark);
    mesh.box(head,{0,0,15},{26,24,4},cyan);
    mesh.rod(head.at(0,0,-2),head.at(0,0,2),8,bolt);
    mesh.rod(head.at(0,0,-4),head.at(0,0,-2),5,cyan);
    const WorkcellProjection projection(layout);
    const auto matrix=projection.imageToBelt();
    Quad corners;
    for(int i=0;i<4;++i) {
        const auto p=matrix*cv::Vec3d(i==1 || i==2 ? 640.:0.,i>=2 ? 480.:0.,1.);
        corners[i]=projection.surface(p[0]/p[2],p[1]/p[2]);
    }
    const auto previous = mesh.id;
    mesh.id = 0;
    for (int i = 0; i < 4; ++i)
    {
        mesh.line(corners[i], corners[(i + 1) % 4], QColor("#418d91"), true);
        mesh.line(head.at(0, 0, -4), corners[i], QColor("#39676d"), true);
    }
    mesh.id = previous;
}
bool isDeltaX2(const QJsonObject& robot)
{
    return robot["model"].toString("Delta X 2") == "Delta X 2";
}

struct RobotMesh
{
    struct Face
    {
        std::array<quint16, 3> vertices;
        QColor color;
    };
    struct Part
    {
        QVector<Vec> vertices;
        QVector<Face> faces;

        void draw(Mesh& mesh, const Mount& robot, const Vec& offset,
                  const QQuaternion& rotation = {}, const Vec& pivot = {}) const
        {
            struct Vertex { Vec world, screen; };
            QVector<Vertex> transformed;
            transformed.reserve(vertices.size());
            for (const auto& point : vertices)
            {
                const Vec p = rotation.rotatedVector(point - pivot) + pivot + offset;
                const auto world = robot.at(p.x(), p.y(), p.z());
                transformed.append({world, mesh.project(world)});
            }
            for (const auto& face : faces)
            {
                const auto [a, b, c] = face.vertices;
                const auto& p = transformed[a];
                const auto& q = transformed[b];
                const auto& r = transformed[c];
                const auto normal = Vec::crossProduct(q.world - p.world, r.world - p.world).normalized();
                mesh.rasterize(p.screen, q.screen, r.screen, mesh.shade(normal, face.color));
            }
        }
    };
    struct Arm { Vec shoulder, axis; };
    struct Link { quint8 arm; Vec top, bottom; };

    bool loaded = false;
    Vec platform;
    std::array<Arm, 3> arms;
    std::array<Link, 6> links;
    Part housing;
    std::array<Part, 3> upper;
    std::array<Part, 6> rods;
    Part movingPlatform;

    RobotMesh()
    {
        QFile file(":/resources/simulation/delta-x2.mesh");
        if (!file.open(QIODevice::ReadOnly) || file.read(4) != "DXM1")
            return;
        QDataStream stream(&file);
        stream.setByteOrder(QDataStream::LittleEndian);
        auto vector = [&](float scale) {
            qint16 x = 0, y = 0, z = 0;
            stream >> x >> y >> z;
            return Vec(x * scale, y * scale, z * scale);
        };
        platform = vector(.05f);
        for (auto& arm : arms)
        {
            arm.shoulder = vector(.05f);
            arm.axis = vector(.001f).normalized();
        }
        for (auto& link : links)
        {
            stream >> link.arm;
            if (link.arm >= arms.size()) return;
            link.top = vector(.05f);
            link.bottom = vector(.05f);
        }
        std::array<QColor, 5> palette;
        for (auto& color : palette)
        {
            quint8 r = 0, g = 0, b = 0;
            stream >> r >> g >> b;
            color = QColor(r,g,b);
        }
        auto readPart = [&](Part& part) {
            quint16 vertexCount = 0, faceCount = 0;
            stream >> vertexCount >> faceCount;
            if (!vertexCount || !faceCount || vertexCount > 4096 || faceCount > 8192)
                return false;
            for (int i = 0; i < vertexCount; ++i) part.vertices.append(vector(.05f));
            for (int i = 0; i < faceCount; ++i)
            {
                quint16 a = 0, b = 0, c = 0;
                quint8 color = 0;
                stream >> a >> b >> c >> color;
                if (a >= vertexCount || b >= vertexCount || c >= vertexCount || color >= palette.size())
                    return false;
                part.faces.append(Face{{a,b,c},palette[color]});
            }
            return stream.status() == QDataStream::Ok;
        };
        if (!readPart(housing)) return;
        for (auto& part : upper)
            if (!readPart(part)) return;
        for (auto& part : rods)
            if (!readPart(part)) return;
        loaded = readPart(movingPlatform) && stream.atEnd();
    }
};

const RobotMesh& deltaX2Mesh()
{
    static const RobotMesh model;
    return model;
}

void support(Mesh& mesh, const Mount& m, float beam, float width, float rear)
{
    constexpr float floor = -WorkcellScene::FloorDrop - 4;
    for (float x : {-width, width})
    {
        mesh.box(m, {x, rear, (floor + beam) / 2}, {8, 10, beam - floor}, bolt);
        mesh.box(m, {x, rear, floor + 2}, {22, 24, 4}, dark);
    }
    mesh.box(m, {0, rear, beam}, {2 * width + 8, 12, 10}, alloy);
    mesh.box(m, {0, (rear - 10) / 2, beam}, {14, rear + 10, 10}, bolt);
}

void gripper(Mesh& mesh, const Mount& m, Vec tool, double w)
{
    mesh.rod(tool + Vec(0, 0, 3), tool + Vec(0, 0, toolLength), 5, bolt);
    mesh.rod(tool, tool + Vec(0, 0, 3), 7, cyan);
    const double angle = qDegreesToRadians(w);
    mesh.rod(tool + Vec(0, 0, 4),
             tool + Vec(0, 0, 4) + (m.x * std::cos(angle) + m.y * std::sin(angle)) * 12, 2,
             partColor);
}

void deltaX2VacuumTool(Mesh& mesh, Mount mount, const Vec& tcp, double w)
{
    // Body and valve travel with XYZ. Only the spindle, nozzle and lower hose
    // fitting follow W, as in the Delta X 2 end-effector assembly guide.
    mount.origin = tcp;
    const float deck = deltaX2VacuumToolLength;
    const QColor white("#f3f2eb"), servo("#353239"), valveMetal("#aab6bc"),
        nozzle("#b8a88b"), tube("#c9dce2"), cup("#24292c");

    mesh.box(mount, {0,0,deck+5}, {28,22,12}, white);
    mesh.box(mount, {-2,0,deck+13}, {21,13,12}, servo);
    mesh.box(mount, {-3,-6.6f,deck+14}, {12,1,3}, QColor("#95547a"));
    mesh.box(mount, {11,-11,deck+11}, {11,10,15}, white);
    mesh.box(mount, {11,-16,deck+11}, {6,1,8}, valveMetal);

    mesh.rod(mount.at(0,0,21), mount.at(0,0,deck), 10, white, 12);
    const double angle = qDegreesToRadians(w);
    Mount spindle = mount;
    spindle.x = mount.x * std::cos(angle) + mount.y * std::sin(angle);
    spindle.y = Vec::crossProduct(spindle.vertical, spindle.x);
    mesh.rod(spindle.at(0,0,13), spindle.at(0,0,22), 8.5, white, 12);
    mesh.rod(spindle.at(0,0,6), spindle.at(0,0,14), 3.6, nozzle, 8);
    mesh.rod(spindle.at(0,0,11), spindle.at(8,0,11), 2.1, nozzle, 8);
    mesh.box(spindle, {5.8f,0,17}, {6,3,4}, white);

    // A small rubber bell with an open rim. Z=0 is the contact plane.
    constexpr std::array<QPointF, 5> lip{{{5.5,0},{5.5,1.2},{3.4,4.8},{2.7,6.5},{3.3,1.0}}};
    auto ring = [&](int section, int side) {
        const double a = side * tau / 12;
        return spindle.at(lip[section].x() * std::cos(a), lip[section].x() * std::sin(a),
                          lip[section].y());
    };
    for (int side = 0; side < 12; ++side)
    {
        for (int i = 0; i < 3; ++i)
            mesh.quad(ring(i,side), ring(i,side+1), ring(i+1,side+1), ring(i+1,side), cup);
        mesh.quad(ring(4,side), ring(4,side+1), ring(0,side+1), ring(0,side), cup);
        mesh.triangle(spindle.at(0,0,3.7), ring(4,side+1), ring(4,side), cup);
    }

    // A short loop from the fixed valve to the rotating inlet gives W a visible
    // reference even though the suction lip is round.
    Vec previous = mount.at(13,-14,deck+10);
    for (int i = 1; i <= 8; ++i)
    {
        const double t = i / 8.;
        const double bend = std::sin(t * tau / 2);
        const double sweep = (1-t) * qDegreesToRadians(-47.) + t * angle;
        const double radius = (1-t) * std::hypot(13.,14.) + t * 8 + 16*bend;
        const auto point = mount.at(radius * std::cos(sweep), radius * std::sin(sweep),
                                    (1-t) * (deck+10) + t * 11 - 5*bend);
        mesh.rod(previous, point, 1.55, tube, 6);
        previous = point;
    }
}

QQuaternion linkFrame(Vec rod, const Vec& hingeAxis)
{
    rod.normalize();
    const Vec side = Vec::crossProduct(hingeAxis, rod).normalized();
    const Vec acrossSocket = Vec::crossProduct(rod, side);
    return QQuaternion::fromAxes(acrossSocket, rod, side);
}

bool drawDeltaX2(Mesh& mesh, const Mount& mount, const Vec& tcp, double w, float base)
{
    const auto& model = deltaX2Mesh();
    if (!model.loaded) return false;
    // Controller XYZ describes the mechanism at the moving platform. Lift the
    // entire mounting frame so the tool still touches the simulated belt at TCP.
    const Vec travel = tcp - model.platform;
    base += deltaX2VacuumToolLength;
    std::array<QQuaternion, 3> rotation;
    std::array<bool, 3> solved{};
    for (const auto& link : model.links)
    {
        if (solved[link.arm]) continue;
        const auto& arm = model.arms[link.arm];
        // Solve the intersection of the upper-arm circle with the fixed-length
        // rod sphere. Keep the assembly branch matching the source CAD pose.
        const Vec fromHinge = link.top - arm.shoulder;
        const Vec alongAxis = arm.axis * Vec::dotProduct(arm.axis, fromHinge);
        const Vec pivot = arm.shoulder + alongAxis;
        const Vec radial = fromHinge - alongAxis;
        const Vec tangent = Vec::crossProduct(arm.axis, radial);
        const Vec destination = link.bottom + travel - pivot;
        const double a = Vec::dotProduct(destination, radial);
        const double b = Vec::dotProduct(destination, tangent);
        const double k = (destination.lengthSquared() + radial.lengthSquared() -
                          (link.bottom - link.top).lengthSquared()) / 2.;
        const double magnitude = std::hypot(a,b);
        if (magnitude < 1e-5 || std::abs(k) > magnitude + .1) return false;
        const double branch = Vec::dotProduct(link.bottom - pivot, tangent) < 0 ? 1 : -1;
        const double radians = std::atan2(b,a) + branch * std::acos(std::clamp(k / magnitude, -1., 1.));
        rotation[link.arm] = QQuaternion::fromAxisAndAngle(arm.axis, qRadiansToDegrees(radians));
        solved[link.arm] = true;
    }
    Mount robot = mount;
    robot.origin = mount.at(0,0,base);
    support(mesh, mount, base + 63, 147, 131);
    model.housing.draw(mesh, robot, {});
    for (size_t i = 0; i < model.arms.size(); ++i)
        model.upper[i].draw(mesh, robot, {}, rotation[i], model.arms[i].shoulder);
    for (size_t i = 0; i < model.links.size(); ++i)
    {
        const auto& link = model.links[i];
        const auto& shoulder = model.arms[link.arm].shoulder;
        const Vec top = shoulder + rotation[link.arm].rotatedVector(link.top - shoulder);
        const Vec bottom = link.bottom + travel;
        // Use the paired sockets' shared hinge direction for roll. A shortest
        // arc between rod directions alone leaves the shape of the cups free
        // to twist relative to their ball studs.
        const auto& axis = model.arms[link.arm].axis;
        const auto rest = linkFrame(link.bottom - link.top, axis);
        const auto posed = linkFrame(bottom - top, axis);
        const auto swing = posed * rest.conjugated();
        model.rods[i].draw(mesh, robot, top - link.top, swing, link.top);
    }
    model.movingPlatform.draw(mesh, robot, travel);
    deltaX2VacuumTool(mesh, mount, robot.at(tcp.x(), tcp.y(), tcp.z() - deltaX2VacuumToolLength), w);
    return true;
}

void robot(Mesh& mesh, const Mount& m, const QJsonObject& device,
           const QJsonObject& state, double contact)
{
    const float base = -contact;
    const Vec tcp(state["x"].toDouble(), state["y"].toDouble(), state["z"].toDouble(-238));
    const double w = state["w"].toDouble();
    if (isDeltaX2(device) && drawDeltaX2(mesh, m, tcp, w, base)) return;
    const auto tool = m.at(tcp.x(), tcp.y(), tcp.z() + base);
    const auto plate = tool + Vec(0, 0, toolLength);
    support(mesh, m, base + 28, 90, 85);
    mesh.rod(m.at(0, 0, base), m.at(0, 0, base + 13), 52, alloy, 6);
    mesh.rod(m.at(0, 0, base + 13), m.at(0, 0, base + 21), 47, dark, 6);
    mesh.rod(m.at(0, 0, base + 21), m.at(0, 0, base + 23), 37, red, 6);
    for (int i = 0; i < 3; ++i)
    {
        const double a = tau * i / 3;
        const Vec radial = m.x * std::cos(a) + m.y * std::sin(a);
        const Vec tangent = -m.x * std::sin(a) + m.y * std::cos(a);
        const Vec shoulder = m.at(0, 0, base) + radial * 48;
        const Vec wrist = plate + radial * 14;
        // Intersect an upper-arm circle in the radial plane with the lower link sphere.
        constexpr double upper = 118, lower = 245;
        const Vec d = wrist - shoulder;
        const double dx = Vec::dotProduct(d, radial), dz = d.z(), distance = std::hypot(dx, dz);
        const double cosAngle = std::clamp(
            (upper * upper + d.lengthSquared() - lower * lower) / (2 * upper * distance), -1., 1.);
        const double angle = std::atan2(dz, dx) + std::acos(cosAngle);
        const Vec elbow =
            shoulder + radial * (upper * std::cos(angle)) + Vec(0, 0, upper * std::sin(angle));
        mesh.rod(shoulder - tangent * 13, shoulder + tangent * 13, 12, dark);
        mesh.rod(shoulder, elbow, 6.5, red);
        mesh.rod(elbow - tangent * 10, elbow + tangent * 10, 4.7, alloy);
        for (float sign : {-1.f, 1.f})
            mesh.rod(elbow + tangent * 8 * sign, wrist + tangent * 8 * sign, 2.8, alloy, 6);
    }
    mesh.rod(plate - Vec(0, 0, 3), plate + Vec(0, 0, 2), 19, dark, 6);
    gripper(mesh, m, tool, w);
}
} // namespace

void WorkcellView3D::updateBasis()
{
    const double a = qDegreesToRadians(azimuth), e = qDegreesToRadians(elevation);
    right = Vec(-std::sin(a), std::cos(a), 0);
    toward = Vec(std::cos(a) * std::cos(e), std::sin(a) * std::cos(e), std::sin(e));
    up = Vec::crossProduct(toward, right);
}
void WorkcellView3D::orbit(QPointF delta)
{
    azimuth = std::remainder(azimuth - delta.x() * .45, 360.);
    elevation = std::clamp(elevation + delta.y() * .38, -89.5, 89.5);
    updateBasis();
}
QVector3D WorkcellView3D::screenOffset(QPointF pixel, QSize viewport) const
{
    const double k = scale(viewport);
    return right * ((pixel.x() - viewport.width() * .5) / k) +
           up * ((viewport.height() * .5 - pixel.y()) / k);
}

void WorkcellView3D::pan(QPointF delta, QSize viewport)
{
    const double k = scale(viewport);
    center += (-right * delta.x() + up * delta.y()) / k;
}

void WorkcellView3D::zoom(double factor, QPointF anchor, QSize viewport)
{
    const auto before = screenOffset(anchor, viewport);
    span = std::clamp(span * factor, 28., 9800.);
    center += before - screenOffset(anchor, viewport);
}

bool WorkcellView3D::focus(QPointF pixel, QSize viewport)
{
    if (frame.isNull() || viewport.isEmpty()) return false;
    const QPoint sample(qFloor(pixel.x() * frame.width() / viewport.width()),
                        qFloor(pixel.y() * frame.height() / viewport.height()));
    if (!frame.rect().contains(sample)) return false;
    const float depthAtPixel = depth[sample.y() * frame.width() + sample.x()];
    if (!std::isfinite(depthAtPixel)) return false;
    center += screenOffset(pixel, viewport) + toward * depthAtPixel;
    return true;
}

double WorkcellView3D::scale(QSize size) const
{
    return std::max(.01, std::min(size.width() / span, size.height() / (span * .70)));
}
void WorkcellView3D::fit(const QJsonObject& layout)
{
    azimuth = -64;
    elevation = 23;
    updateBasis();
    double xmin = 0, xmax = 0, ymin = 0, ymax = 0;
    bool empty = true;
    auto include = [&](Vec p)
    {
        const double x = Vec::dotProduct(p, right), y = Vec::dotProduct(p, up);
        if (empty)
        {
            xmin = xmax = x;
            ymin = ymax = y;
            empty = false;
        }
        xmin = std::min(x, xmin);
        xmax = std::max(x, xmax);
        ymin = std::min(y, ymin);
        ymax = std::max(y, ymax);
    };
    const auto contact = layout["conveyor0"].toObject()["contactZ"].toDouble(-280);
    for (const auto& id : WorkcellScene::deviceIds())
    {
        if (!layout.contains(id))
            continue;
        const auto d = layout[id].toObject();
        const Mount m(d);
        float w = 12, h = 12, top = 10, bottom = -WorkcellScene::FloorDrop - 4;
        if (id == "robot0")
        {
            w = h = 153;
            top = 33 - contact;
            if (isDeltaX2(d) && deltaX2Mesh().loaded)
            {
                top = 68 + deltaX2VacuumToolLength - contact;
                w = h = 206;
            }
            bottom = 0;
        }
        if (id == "conveyor0")
        {
            w = d["length"].toDouble() / 2 + 10;
            h = d["width"].toDouble() / 2 + 4;
            top = 0;
        }
        if (id == "camera0")
        {
            const float field = d["fieldWidth"].toDouble();
            for (float x : {-.5f * field, .5f * field})
                for (float y : {-.375f * field, .375f * field})
                    include(m.at(x, y, 0));
            w = 14;
            h = 14;
            top = d["height"].toDouble(WorkcellScene::CameraHeight) + 20;
            include(m.at(0, 70, top));
            include(m.at(0, 70, bottom));
        }
        for (float x : {-w, w})
            for (float y : {-h, h})
                for (float z : {bottom, top})
                    include(m.at(x, y, z));
    }
    center = right * ((xmin + xmax) / 2) + up * ((ymin + ymax) / 2);
    span = empty ? 600 : std::max({160., (xmax - xmin) * 1.12, (ymax - ymin) * 1.12 / .70});
    // Keep the orbit pivot inside the scene along the original line of sight.
    if (!empty)
    {
        Vec pivot;
        for (const auto& key : layout.keys())
            pivot += Mount(layout[key].toObject()).origin;
        pivot /= layout.size();
        pivot.setZ(-contact * .4);
        center += toward * Vec::dotProduct(pivot, toward);
    }
}
std::optional<QPointF> WorkcellView3D::beltPoint(QPointF pixel, QSize viewport) const
{
    // At a nearly horizontal viewing angle, moving a few pixels can project
    // a device outside the workcell. Keep orbit available and require an
    // oblique or Top view for edits on the XY plane.
    if (std::abs(toward.z()) < .09f) return std::nullopt;
    QVector3D p = center + screenOffset(pixel, viewport);
    p -= toward * (p.z() / toward.z());
    return QPointF(p.x(), p.y());
}
QString WorkcellView3D::deviceAt(QPoint p) const
{
    p = QPoint(qFloor(p.x() * pixelRatio), qFloor(p.y() * pixelRatio));
    if (!devices.rect().contains(p))
        return {};
    const auto id = devices.constScanLine(p.y())[p.x()];
    return id ? WorkcellScene::deviceIds().value(id - 1) : QString{};
}
const QImage& WorkcellView3D::render(QSize size, const QJsonObject& layout,
                                     const QJsonObject& state, const QString& selected)
{
    if (size.isEmpty())
        return frame;
    // Supersample fine links and cap the buffers on large external displays.
    pixelRatio = std::min(2., std::sqrt(2600000. / (double(size.width()) * size.height())));
    size = QSize(qMax(1, qRound(size.width() * pixelRatio)),
                 qMax(1, qRound(size.height() * pixelRatio)));
    if (frame.size() != size)
    {
        frame = QImage(size, QImage::Format_RGB32);
        devices = QImage(size, QImage::Format_Grayscale8);
        depth.resize(size.width() * size.height());
    }
    for (int y = 0; y < size.height(); ++y)
    {
        const float t = float(y) / size.height();
        auto* row = reinterpret_cast<QRgb*>(frame.scanLine(y));
        std::fill_n(row, size.width(), qRgb(21 + t * 8, 31 + t * 10, 40 + t * 12));
    }
    devices.fill(0);
    std::fill(depth.begin(), depth.end(), -std::numeric_limits<float>::infinity());
    Mesh mesh{frame, devices, depth, right, up, toward, center, float(scale(size))};
    const auto ids = WorkcellScene::deviceIds();
    mesh.selected = ids.indexOf(selected) + 1;
    const auto floor = -WorkcellScene::FloorDrop - 4;
    // Bound the grid work even when the camera is almost level with the belt.
    constexpr int limit = 1800;
    if (toward.z() >= 0)
        for (int i = -limit; i <= limit; i += 50)
        {
            const QColor color = i % 250 ? QColor("#293843") : QColor("#34444e");
            mesh.line(Vec(i, -limit, floor), Vec(i, limit, floor), color);
            mesh.line(Vec(-limit, i, floor), Vec(limit, i, floor), color);
        }
    const double contact = layout["conveyor0"].toObject()["contactZ"].toDouble(-280);
    for (int i = 0; i < ids.size(); ++i)
    {
        const auto& id = ids[i];
        if (!layout.contains(id))
            continue;
        const auto d = layout[id].toObject();
        const Mount m(d);
        mesh.id = i + 1;
        if (id == "robot0")
            robot(mesh, m, d, state, contact);
        else if (id == "conveyor0")
            conveyor(mesh, m, d, state["travel"].toDouble());
        else if (id == "camera0")
            camera(mesh, m, d, layout);
        else
        {
            mesh.box(m, {0, 0, 1}, {18, 15, 10}, dark);
            mesh.rod(m.at(0, -9, 6), m.at(0, 9, 6), 7, partColor);
        }
    }
    mesh.id = 0;
    const auto stand=layout["robot0"].toObject()["placeStand"].toArray();
    if (stand.size()==3) {
        const Mount mount(layout["robot0"].toObject());
        const float x=stand[0].toDouble(), y=stand[1].toDouble(), top=stand[2].toDouble()-contact-4;
        mesh.box(mount,{x,y,float((top+floor)/2)},{38,30,float(top-floor)},bolt);
        mesh.box(mount,{x,y,top-1},{46,38,2},cyan);
    }
    for (const auto& item : state["parts"].toArray())
    {
        auto p = item.toObject();
        Vec point(p["x"].toDouble(), p["y"].toDouble(), p["z"].toDouble(contact) - contact);
        auto belt = layout["conveyor0"].toObject();
        belt["angle"] = belt["angle"].toDouble() + p["angle"].toDouble();
        const Mount mount(belt);
        if (belt["orientedParts"].toBool()) {
            // Draw the same three sections that form the camera silhouette.
            auto section = [&](int first, int last, QColor color) {
                const auto a = WorkcellScene::paddleOutline[first], b = WorkcellScene::paddleOutline[last];
                Mount part = mount;
                part.origin = point;
                mesh.box(part, {float((a.x()+b.x())/2),0,-2},
                         {float(b.x()-a.x()),float(2*std::abs(a.y())),4}, color);
            };
            section(0,1,partColor);
            section(2,3,partColor);
            section(4,5,QColor("#ff9350"));
            continue;
        }
        const auto partPoint = [&](double angle)
        { return point + mount.x * (6 * std::cos(angle)) + mount.y * (4 * std::sin(angle)); };
        for (int i = 0; i < 12; ++i)
        {
            const auto a = partPoint(tau * i / 12), b = partPoint(tau * (i + 1) / 12);
            mesh.triangle(point, a, b, partColor);
            mesh.quad(a, b, b - Vec(0, 0, 4), a - Vec(0, 0, 4), partColor);
        }
    }
    return frame;
}
