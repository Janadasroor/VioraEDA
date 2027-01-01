// File: pcb/ui/pcb_3d_view.cpp
// ============================================================================
/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */
#include "pcb_3d_view.h"
#include "../items/component_item.h"
#include "../items/pad_item.h"
#include "../items/pcb_item.h"
#include "../items/trace_item.h"
#include "../items/via_item.h"
#include "../items/copper_pour_item.h"
#include "../items/image_item.h"
#include "../layers/pcb_layer.h"
#include "config_manager.h"
#include "../../footprints/footprint_library.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QLineF>
#include <QPainter>
#include <QRegularExpression>
#include <QGraphicsLineItem>
#include <QGraphicsRectItem>
#include <QGraphicsEllipseItem>
#include <QGraphicsPathItem>
#include <QGraphicsPolygonItem>
#include <QKeyEvent>
#include <QSurfaceFormat>
#include <QOpenGLContext>
#include <QtMath>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <limits>
#include <numeric>

using Flux::Model::Footprint3DModel;

namespace {

constexpr float kBoardThickness = 1.6f;
constexpr float kCopperZTop = 0.82f;
constexpr float kCopperZBottom = -0.82f;
constexpr float kCopperThickness = 0.05f;
constexpr int kSpnavEventMotion = 1;
constexpr int kSpnavEventButton = 2;

struct SpnavMotionEvent {
    int type;
    int x, y, z;
    int rx, ry, rz;
    unsigned int period;
};
struct SpnavButtonEvent {
    int type;
    int press;
    int bnum;
};
union SpnavEvent {
    int type;
    SpnavMotionEvent motion;
    SpnavButtonEvent button;
};

QVector3D colorToVec3(const QColor& c) {
    return QVector3D(c.redF(), c.greenF(), c.blueF());
}

bool isFinite3(const QVector3D& v) {
    return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
}

void appendTri(QVector<PCB3DView::Vertex>& out, const QVector3D& a, const QVector3D& b, const QVector3D& c) {
    const QVector3D n = QVector3D::normal(a, b, c);
    out.push_back({a, n});
    out.push_back({b, n});
    out.push_back({c, n});
}

void appendQuad(QVector<PCB3DView::Vertex>& out,
                const QVector3D& a, const QVector3D& b, const QVector3D& c, const QVector3D& d,
                const QVector3D& normal) {
    out.push_back({a, normal});
    out.push_back({b, normal});
    out.push_back({c, normal});
    out.push_back({a, normal});
    out.push_back({c, normal});
    out.push_back({d, normal});
}

void appendRing(QVector<PCB3DView::Vertex>& out,
                float cx, float cy, float rIn, float rOut, float z, bool upNormal,
                int segments = 24) {
    if (rOut <= rIn + 1e-6f) return;
    const QVector3D n = upNormal ? QVector3D(0, 0, 1) : QVector3D(0, 0, -1);
    for (int i = 0; i < segments; ++i) {
        const float a0 = float(i) * float(2.0 * M_PI / segments);
        const float a1 = float(i + 1) * float(2.0 * M_PI / segments);
        const QVector3D o0(cx + rOut * std::cos(a0), cy + rOut * std::sin(a0), z);
        const QVector3D o1(cx + rOut * std::cos(a1), cy + rOut * std::sin(a1), z);
        const QVector3D i1(cx + rIn * std::cos(a1), cy + rIn * std::sin(a1), z);
        const QVector3D i0(cx + rIn * std::cos(a0), cy + rIn * std::sin(a0), z);
        if (upNormal) appendQuad(out, o0, o1, i1, i0, n);
        else appendQuad(out, o0, i0, i1, o1, n);
    }
}

void appendDisk(QVector<PCB3DView::Vertex>& out,
                float cx, float cy, float radius, float z, bool upNormal,
                int segments = 20) {
    if (radius <= 1e-6f) return;
    const QVector3D n = upNormal ? QVector3D(0, 0, 1) : QVector3D(0, 0, -1);
    const QVector3D center(cx, cy, z);
    for (int i = 0; i < segments; ++i) {
        const float a0 = float(i) * float(2.0 * M_PI / segments);
        const float a1 = float(i + 1) * float(2.0 * M_PI / segments);
        const QVector3D p0(cx + radius * std::cos(a0), cy + radius * std::sin(a0), z);
        const QVector3D p1(cx + radius * std::cos(a1), cy + radius * std::sin(a1), z);
        out.push_back({center, n});
        if (upNormal) {
            out.push_back({p0, n});
            out.push_back({p1, n});
        } else {
            out.push_back({p1, n});
            out.push_back({p0, n});
        }
    }
}

void appendCylinder(QVector<PCB3DView::Vertex>& out,
                    float cx, float cy, float radius, float zTop, float zBot,
                    int segments = 24) {
    if (radius <= 1e-6f || zTop <= zBot) return;
    for (int i = 0; i < segments; ++i) {
        const float a0 = float(i) * float(2.0 * M_PI / segments);
        const float a1 = float(i + 1) * float(2.0 * M_PI / segments);
        const QVector3D p0(cx + radius * std::cos(a0), cy + radius * std::sin(a0), zTop);
        const QVector3D p1(cx + radius * std::cos(a1), cy + radius * std::sin(a1), zTop);
        const QVector3D p2(cx + radius * std::cos(a1), cy + radius * std::sin(a1), zBot);
        const QVector3D p3(cx + radius * std::cos(a0), cy + radius * std::sin(a0), zBot);
        const QVector3D n(std::cos((a0 + a1) * 0.5f), std::sin((a0 + a1) * 0.5f), 0.0f);
        appendQuad(out, p0, p1, p2, p3, n);
    }
}

void appendBoxAt(QVector<PCB3DView::Vertex>& out,
                 float x0, float x1, float y0, float y1, float z0, float z1) {
    if (x1 <= x0 + 1e-5f || y1 <= y0 + 1e-5f || z1 <= z0 + 1e-5f) return;
    const QVector3D b0(x0, y0, z0), b1(x1, y0, z0), b2(x1, y1, z0), b3(x0, y1, z0);
    const QVector3D t0(x0, y0, z1), t1(x1, y0, z1), t2(x1, y1, z1), t3(x0, y1, z1);
    appendQuad(out, t0, t1, t2, t3, {0, 0, 1});
    appendQuad(out, b0, b3, b2, b1, {0, 0, -1});
    appendQuad(out, b0, b1, t1, t0, {0, -1, 0});
    appendQuad(out, b2, b3, t3, t2, {0, 1, 0});
    appendQuad(out, b1, b2, t2, t1, {1, 0, 0});
    appendQuad(out, b3, b0, t0, t3, {-1, 0, 0});
}

void appendCappedCylinder(QVector<PCB3DView::Vertex>& out,
                          float cx, float cy, float radius, float z0, float z1,
                          int segments = 20) {
    if (radius <= 1e-5f || z1 <= z0 + 1e-5f) return;
    appendCylinder(out, cx, cy, radius, z1, z0, segments);
    const QVector3D topCenter(cx, cy, z1);
    const QVector3D botCenter(cx, cy, z0);
    for (int i = 0; i < segments; ++i) {
        const float a0 = float(i) * float(2.0 * M_PI / segments);
        const float a1 = float(i + 1) * float(2.0 * M_PI / segments);
        const QVector3D t0(cx + radius * std::cos(a0), cy + radius * std::sin(a0), z1);
        const QVector3D t1(cx + radius * std::cos(a1), cy + radius * std::sin(a1), z1);
        out.push_back({topCenter, {0, 0, 1}});
        out.push_back({t0, {0, 0, 1}});
        out.push_back({t1, {0, 0, 1}});
        const QVector3D b0(cx + radius * std::cos(a0), cy + radius * std::sin(a0), z0);
        const QVector3D b1(cx + radius * std::cos(a1), cy + radius * std::sin(a1), z0);
        out.push_back({botCenter, {0, 0, -1}});
        out.push_back({b1, {0, 0, -1}});
        out.push_back({b0, {0, 0, -1}});
    }
}

void appendSilkSegment(QVector<PCB3DView::Vertex>& out,
                       float x0, float y0, float x1, float y1,
                       float halfW, float z, bool topFace) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-8f) return;
    const float inv = halfW / std::sqrt(lenSq);
    const float nx = -dy * inv;
    const float ny = dx * inv;
    const QVector3D a(x0 + nx, y0 + ny, z);
    const QVector3D b(x1 + nx, y1 + ny, z);
    const QVector3D c(x1 - nx, y1 - ny, z);
    const QVector3D d(x0 - nx, y0 - ny, z);
    if (topFace) appendQuad(out, a, d, c, b, {0, 0, 1.0f});
    else appendQuad(out, a, b, c, d, {0, 0, -1.0f});
}

void appendSilkStrokeText(QVector<PCB3DView::Vertex>& out,
                          const QString& text,
                          float cx, float cy, float rotDeg3D,
                          float charH, float z, bool topFace, int justify = 0) {
    // Compact single-stroke PCB vector font (coordinates in 0..4 X, 0..6 Y)
    struct Seg { float x0, y0, x1, y1; };
    struct SegSlice { const Seg* data; int count; };
    auto glyphStrokes = [](QChar ch) -> SegSlice {
        static constexpr Seg g0[] = {{0,1,0,5},{0,5,1,6},{1,6,3,6},{3,6,4,5},{4,5,4,1},{4,1,3,0},{3,0,1,0},{1,0,0,1},{0.5f,1.5f,3.5f,4.5f}};
        static constexpr Seg g1[] = {{1,4.5f,2.5f,6},{2.5f,6,2.5f,0},{1,0,4,0}};
        static constexpr Seg g2[] = {{0,4.8f,1,6},{1,6,3,6},{3,6,4,4.8f},{4,4.8f,4,3.8f},{4,3.8f,0,0},{0,0,4,0}};
        static constexpr Seg g3[] = {{0,5,1,6},{1,6,3,6},{3,6,4,5},{4,5,4,3.8f},{4,3.8f,3,3},{1.5f,3,3,3},{3,3,4,2.2f},{4,2.2f,4,1},{4,1,3,0},{3,0,1,0},{1,0,0,1}};
        static constexpr Seg g4[] = {{3.2f,0,3.2f,6},{3.2f,6,0,2},{0,2,4,2}};
        static constexpr Seg g5[] = {{4,6,0,6},{0,6,0,3.3f},{0,3.3f,3,3.3f},{3,3.3f,4,2.3f},{4,2.3f,4,1},{4,1,3,0},{3,0,1,0},{1,0,0,1}};
        static constexpr Seg g6[] = {{3.5f,6,1,6},{1,6,0,4.8f},{0,4.8f,0,1},{0,1,1,0},{1,0,3,0},{3,0,4,1},{4,1,4,2.5f},{4,2.5f,3,3.3f},{3,3.3f,0,3.3f}};
        static constexpr Seg g7[] = {{0,6,4,6},{4,6,1.2f,0}};
        static constexpr Seg g8[] = {{1,3,0,4},{0,4,0,5},{0,5,1,6},{1,6,3,6},{3,6,4,5},{4,5,4,4},{4,4,3,3},{1,3,3,3},{1,3,0,2},{0,2,0,1},{0,1,1,0},{1,0,3,0},{3,0,4,1},{4,1,4,2},{4,2,3,3}};
        static constexpr Seg g9[] = {{0.5f,0,3,0},{3,0,4,1.2f},{4,1.2f,4,5},{4,5,3,6},{3,6,1,6},{1,6,0,5},{0,5,0,3.8f},{0,3.8f,1,3},{1,3,4,3}};
        static constexpr Seg gA[] = {{0,0,2,6},{2,6,4,0},{0.8f,2.2f,3.2f,2.2f}};
        static constexpr Seg gB[] = {{0,0,0,6},{0,6,3,6},{3,6,4,5},{4,5,4,4},{4,4,3,3.2f},{0,3.2f,3,3.2f},{3,3.2f,4,2.4f},{4,2.4f,4,1},{4,1,3,0},{3,0,0,0}};
        static constexpr Seg gC[] = {{4,5,3,6},{3,6,1,6},{1,6,0,5},{0,5,0,1},{0,1,1,0},{1,0,3,0},{3,0,4,1}};
        static constexpr Seg gD[] = {{0,0,0,6},{0,6,2.5f,6},{2.5f,6,4,4.5f},{4,4.5f,4,1.5f},{4,1.5f,2.5f,0},{2.5f,0,0,0}};
        static constexpr Seg gE[] = {{4,6,0,6},{0,6,0,0},{0,0,4,0},{0,3.2f,3,3.2f}};
        static constexpr Seg gF[] = {{4,6,0,6},{0,6,0,0},{0,3.2f,3,3.2f}};
        static constexpr Seg gG[] = {{4,5,3,6},{3,6,1,6},{1,6,0,5},{0,5,0,1},{0,1,1,0},{1,0,3,0},{3,0,4,1},{4,1,4,3},{4,3,2.2f,3}};
        static constexpr Seg gH[] = {{0,0,0,6},{4,0,4,6},{0,3,4,3}};
        static constexpr Seg gI[] = {{1,6,3,6},{2,6,2,0},{1,0,3,0}};
        static constexpr Seg gJ[] = {{1,6,4,6},{3,6,3,1},{3,1,2,0},{2,0,1,0},{1,0,0,1}};
        static constexpr Seg gK[] = {{0,0,0,6},{4,6,0,2.8f},{1.2f,3.7f,4,0}};
        static constexpr Seg gL[] = {{0,6,0,0},{0,0,4,0}};
        static constexpr Seg gM[] = {{0,0,0,6},{0,6,2,2.5f},{2,2.5f,4,6},{4,6,4,0}};
        static constexpr Seg gN[] = {{0,0,0,6},{0,6,4,0},{4,0,4,6}};
        static constexpr Seg gO[] = {{0,1,0,5},{0,5,1,6},{1,6,3,6},{3,6,4,5},{4,5,4,1},{4,1,3,0},{3,0,1,0},{1,0,0,1}};
        static constexpr Seg gP[] = {{0,0,0,6},{0,6,3,6},{3,6,4,5},{4,5,4,3.8f},{4,3.8f,3,2.8f},{3,2.8f,0,2.8f}};
        static constexpr Seg gQ[] = {{0,1,0,5},{0,5,1,6},{1,6,3,6},{3,6,4,5},{4,5,4,1},{4,1,3,0},{3,0,1,0},{1,0,0,1},{2.5f,1.5f,4.2f,-0.2f}};
        static constexpr Seg gR[] = {{0,0,0,6},{0,6,3,6},{3,6,4,5},{4,5,4,3.8f},{4,3.8f,3,2.8f},{3,2.8f,0,2.8f},{2.2f,2.8f,4,0}};
        static constexpr Seg gS[] = {{4,5,3,6},{3,6,1,6},{1,6,0,5},{0,5,0,4},{0,4,1,3.2f},{1,3.2f,3,2.8f},{3,2.8f,4,2},{4,2,4,1},{4,1,3,0},{3,0,1,0},{1,0,0,1}};
        static constexpr Seg gT[] = {{0,6,4,6},{2,6,2,0}};
        static constexpr Seg gU[] = {{0,6,0,1},{0,1,1,0},{1,0,3,0},{3,0,4,1},{4,1,4,6}};
        static constexpr Seg gV[] = {{0,6,2,0},{2,0,4,6}};
        static constexpr Seg gW[] = {{0,6,0.8f,0},{0.8f,0,2,3.2f},{2,3.2f,3.2f,0},{3.2f,0,4,6}};
        static constexpr Seg gX[] = {{0,6,4,0},{0,0,4,6}};
        static constexpr Seg gY[] = {{0,6,2,3},{4,6,2,3},{2,3,2,0}};
        static constexpr Seg gZ[] = {{0,6,4,6},{4,6,0,0},{0,0,4,0}};
        static constexpr Seg gDash[] = {{0.5f,3,3.5f,3}};
        static constexpr Seg gUnd[] = {{0,0,4,0}};
        static constexpr Seg gPlus[] = {{0.5f,3,3.5f,3},{2,1.5f,2,4.5f}};
        static constexpr Seg gDot[] = {{1.7f,0,2.3f,0},{2.3f,0,2.3f,0.6f},{2.3f,0.6f,1.7f,0.6f}};
        static constexpr Seg gSlash[] = {{0.5f,0,3.5f,6}};
        static constexpr Seg gColon[] = {{1.8f,1.2f,2.2f,1.2f},{1.8f,4.5f,2.2f,4.5f}};
        static constexpr Seg gLP[] = {{3,6,1.5f,4.5f},{1.5f,4.5f,1.5f,1.5f},{1.5f,1.5f,3,0}};
        static constexpr Seg gRP[] = {{1,6,2.5f,4.5f},{2.5f,4.5f,2.5f,1.5f},{2.5f,1.5f,1,0}};
        #define RET_G(arr) return {arr, int(sizeof(arr)/sizeof(arr[0]))}
        switch (ch.toUpper().unicode()) {
        case '0': RET_G(g0); case '1': RET_G(g1); case '2': RET_G(g2); case '3': RET_G(g3);
        case '4': RET_G(g4); case '5': RET_G(g5); case '6': RET_G(g6); case '7': RET_G(g7);
        case '8': RET_G(g8); case '9': RET_G(g9); case 'A': RET_G(gA); case 'B': RET_G(gB);
        case 'C': RET_G(gC); case 'D': RET_G(gD); case 'E': RET_G(gE); case 'F': RET_G(gF);
        case 'G': RET_G(gG); case 'H': RET_G(gH); case 'I': RET_G(gI); case 'J': RET_G(gJ);
        case 'K': RET_G(gK); case 'L': RET_G(gL); case 'M': RET_G(gM); case 'N': RET_G(gN);
        case 'O': RET_G(gO); case 'P': RET_G(gP); case 'Q': RET_G(gQ); case 'R': RET_G(gR);
        case 'S': RET_G(gS); case 'T': RET_G(gT); case 'U': RET_G(gU); case 'V': RET_G(gV);
        case 'W': RET_G(gW); case 'X': RET_G(gX); case 'Y': RET_G(gY); case 'Z': RET_G(gZ);
        case '-': RET_G(gDash); case '_': RET_G(gUnd); case '+': RET_G(gPlus);
        case '.': RET_G(gDot); case '/': RET_G(gSlash); case ':': RET_G(gColon);
        case '(': RET_G(gLP); case ')': RET_G(gRP);
        case 0x2192: { // right arrow →
            static constexpr Seg gArr[] = {{0,3,4,3},{2.6f,4.5f,4,3},{2.6f,1.5f,4,3}};
            RET_G(gArr);
        }
        default: return {nullptr, 0};
        }
        #undef RET_G
    };

    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) return;
    const float scale = std::clamp(charH, 0.55f, 2.4f) / 6.0f;
    const float adv = 5.4f * scale;
    const float totalW = (trimmed.size() - 1) * adv + 4.0f * scale;
    const float startX = (justify < 0) ? 0.0f : ((justify > 0) ? -totalW : (-totalW * 0.5f));
    const float startY = -3.0f * scale;
    const float strokeHalf = std::clamp(charH * 0.085f, 0.045f, 0.14f);
    const float rad = rotDeg3D * float(M_PI / 180.0);
    const float cs = std::cos(rad);
    const float sn = std::sin(rad);
    const float xMirror = topFace ? 1.0f : -1.0f;

    auto xf = [&](float lx, float ly, float& ox, float& oy) {
        const float mx = lx * xMirror;
        ox = cx + mx * cs - ly * sn;
        oy = cy + mx * sn + ly * cs;
    };

    for (int i = 0; i < trimmed.size(); ++i) {
        const SegSlice segs = glyphStrokes(trimmed[i]);
        const float gx = startX + i * adv;
        for (int si = 0; si < segs.count; ++si) {
            const Seg& s = segs.data[si];
            float x0, y0, x1, y1;
            xf(gx + s.x0 * scale, startY + s.y0 * scale, x0, y0);
            xf(gx + s.x1 * scale, startY + s.y1 * scale, x1, y1);
            appendSilkSegment(out, x0, y0, x1, y1, strokeHalf, z, topFace);
        }
    }
}

void appendThickSegment(QVector<PCB3DView::Vertex>& out,
                        const QPointF& a, const QPointF& b,
                        float width, float z, const QVector3D& normal) {
    QVector2D d(float(b.x() - a.x()), float(b.y() - a.y()));
    if (d.lengthSquared() < 1e-9f) return;
    d.normalize();
    QVector2D n(-d.y(), d.x());
    const float hw = std::max(0.01f, width * 0.5f);
    const QVector3D p1(float(a.x()), float(-a.y()), z);
    const QVector3D p2(float(b.x()), float(-b.y()), z);
    const QVector3D o(n.x() * hw, -n.y() * hw, 0.0f);
    if (normal.z() > 0) appendQuad(out, p1 - o, p2 - o, p2 + o, p1 + o, normal);
    else appendQuad(out, p1 - o, p1 + o, p2 + o, p2 - o, normal);
}

void appendTraceCapFace(QVector<PCB3DView::Vertex>& out,
                        const QVector3D& center, const QVector3D& dir, const QVector3D& side,
                        float radius, float startAngle, float endAngle,
                        const QVector3D& normal, int segments = 12) {
    QVector3D prev = center + (std::cos(startAngle) * dir + std::sin(startAngle) * side) * radius;
    for (int i = 1; i <= segments; ++i) {
        const float t = startAngle + (endAngle - startAngle) * (float(i) / float(segments));
        const QVector3D cur = center + (std::cos(t) * dir + std::sin(t) * side) * radius;
        if (normal.z() > 0.0f) appendTri(out, center, prev, cur);
        else appendTri(out, center, cur, prev);
        prev = cur;
    }
}

void appendTraceCapWall(QVector<PCB3DView::Vertex>& out,
                        const QVector3D& centerTop, const QVector3D& centerBot,
                        const QVector3D& dir, const QVector3D& side,
                        float radius, float startAngle, float endAngle,
                        int segments = 12) {
    QVector3D prevTop = centerTop + (std::cos(startAngle) * dir + std::sin(startAngle) * side) * radius;
    QVector3D prevBot = centerBot + (std::cos(startAngle) * dir + std::sin(startAngle) * side) * radius;
    for (int i = 1; i <= segments; ++i) {
        const float t = startAngle + (endAngle - startAngle) * (float(i) / float(segments));
        const QVector3D curTop = centerTop + (std::cos(t) * dir + std::sin(t) * side) * radius;
        const QVector3D curBot = centerBot + (std::cos(t) * dir + std::sin(t) * side) * radius;
        QVector3D mid = ((prevTop + curTop) * 0.5f) - centerTop;
        QVector3D normal(mid.x(), mid.y(), 0.0f);
        if (normal.lengthSquared() < 1e-9f) normal = QVector3D(side.x(), side.y(), 0.0f);
        normal.normalize();
        appendQuad(out, prevTop, curTop, curBot, prevBot, normal);
        prevTop = curTop;
        prevBot = curBot;
    }
}

void appendCopperTrace(QVector<PCB3DView::Vertex>& out,
                       const QPointF& a, const QPointF& b,
                       float width, float zFace, float zBase, bool topLayer) {
    QVector2D d(float(b.x() - a.x()), float(-(b.y() - a.y())));
    if (d.lengthSquared() < 1e-9f) return;
    d.normalize();
    const QVector2D n(-d.y(), d.x());
    const float hw = std::max(0.01f, width * 0.5f);
    const QVector3D dir(d.x(), d.y(), 0.0f);
    const QVector3D side(n.x(), n.y(), 0.0f);
    const QVector3D normal = topLayer ? QVector3D(0, 0, 1) : QVector3D(0, 0, -1);
    const QVector3D aTop(float(a.x()), float(-a.y()), zFace);
    const QVector3D bTop(float(b.x()), float(-b.y()), zFace);
    const QVector3D aBot(float(a.x()), float(-a.y()), zBase);
    const QVector3D bBot(float(b.x()), float(-b.y()), zBase);
    const QVector3D left = side * hw;
    const QVector3D right = side * -hw;
    if (topLayer) appendQuad(out, aTop + left, bTop + left, bTop + right, aTop + right, normal);
    else appendQuad(out, aTop + left, aTop + right, bTop + right, bTop + left, normal);
    appendTraceCapFace(out, aTop, -dir, side, hw, -float(M_PI_2), float(M_PI_2), normal, 6);
    appendTraceCapFace(out, bTop, dir, side, hw, -float(M_PI_2), float(M_PI_2), normal, 6);
    appendQuad(out, aTop + left, bTop + left, bBot + left, aBot + left, side);
    appendQuad(out, bTop + right, aTop + right, aBot + right, bBot + right, -side);
}

void appendMappedQuad(QVector<PCB3DView::Vertex>& out,
                      const QPointF& tl, const QPointF& tr, const QPointF& br, const QPointF& bl,
                      float z, const QVector3D& normal) {
    const QVector3D a(float(tl.x()), float(-tl.y()), z);
    const QVector3D b(float(tr.x()), float(-tr.y()), z);
    const QVector3D c(float(br.x()), float(-br.y()), z);
    const QVector3D d(float(bl.x()), float(-bl.y()), z);
    if (normal.z() > 0.0f) appendQuad(out, a, d, c, b, normal);
    else appendQuad(out, a, b, c, d, normal);
}

void appendPolygonWalls(QVector<PCB3DView::Vertex>& out,
                        const QPolygonF& poly, float zTop, float zBot) {
    if (poly.size() < 2) return;
    const int last = poly.size() - 1;
    for (int i = 0; i < last; ++i) {
        const QPointF& p0 = poly[i];
        const QPointF& p1 = poly[i + 1];
        if (QLineF(p0, p1).length() < 1e-6) continue;
        const QVector3D a(float(p0.x()), float(-p0.y()), zBot);
        const QVector3D b(float(p1.x()), float(-p1.y()), zBot);
        const QVector3D c(float(p1.x()), float(-p1.y()), zTop);
        const QVector3D d(float(p0.x()), float(-p0.y()), zTop);
        QVector3D normal = QVector3D::crossProduct(c - b, a - b).normalized();
        if (normal.lengthSquared() < 1e-9f) continue;
        appendQuad(out, a, b, c, d, normal);
    }
}

qreal polygonSignedArea(const QPolygonF& poly) {
    if (poly.size() < 3) return 0.0;
    qreal area = 0.0;
    const int last = poly.size() - 1;
    for (int i = 0; i < last; ++i) {
        const QPointF& a = poly[i];
        const QPointF& b = poly[i + 1];
        area += (a.x() * b.y()) - (b.x() * a.y());
    }
    return area * 0.5;
}

QPolygonF ensureClosedPolygon(QPolygonF poly) {
    if (poly.size() >= 3 && poly.first() != poly.last()) poly << poly.first();
    return poly;
}

bool pointsNear2D(const QPointF& a, const QPointF& b, qreal eps = 1e-3) {
    return QLineF(a, b).length() <= eps;
}

QList<QPolygonF> buildClosedPolygonsFromSegments(const QList<QPair<QPointF, QPointF>>& segments) {
    QList<QPolygonF> polygons;
    if (segments.isEmpty()) return polygons;
    QVector<bool> used(segments.size(), false);
    for (int i = 0; i < segments.size(); ++i) {
        if (used[i]) continue;
        QPolygonF poly;
        QPointF start = segments[i].first;
        QPointF current = segments[i].second;
        poly << start << current;
        used[i] = true;
        bool advanced = true;
        while (advanced) {
            advanced = false;
            for (int j = 0; j < segments.size(); ++j) {
                if (used[j]) continue;
                const QPointF& a = segments[j].first;
                const QPointF& b = segments[j].second;
                if (pointsNear2D(a, current)) {
                    current = b; poly << current; used[j] = true; advanced = true; break;
                }
                if (pointsNear2D(b, current)) {
                    current = a; poly << current; used[j] = true; advanced = true; break;
                }
            }
            if (poly.size() >= 4 && pointsNear2D(current, start)) {
                if (!pointsNear2D(poly.last(), poly.first())) poly << poly.first();
                break;
            }
        }
        if (poly.size() >= 4 && pointsNear2D(poly.first(), poly.last()))
            polygons.append(ensureClosedPolygon(poly));
    }
    return polygons;
}

// ---------------------------------------------------------------------------
// Polygon triangulation: hole bridging + ear clipping (replaces grid tiling)
// ---------------------------------------------------------------------------
bool pointInTri(const QPointF& p, const QPointF& a, const QPointF& b, const QPointF& c) {
    const qreal d1 = (p.x() - b.x()) * (a.y() - b.y()) - (a.x() - b.x()) * (p.y() - b.y());
    const qreal d2 = (p.x() - c.x()) * (b.y() - c.y()) - (b.x() - c.x()) * (p.y() - c.y());
    const qreal d3 = (p.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (p.y() - a.y());
    const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(hasNeg && hasPos);
}

QVector<int> earClipTriangulate(const QPolygonF& poly) {
    QVector<int> out;
    const int n = poly.size();
    if (n < 3) return out;
    out.reserve((n - 2) * 3);
    QVector<int> rem;
    rem.reserve(n);
    if (polygonSignedArea(poly) >= 0.0) {
        for (int i = 0; i < n; ++i) rem.push_back(i);
    } else {
        for (int i = n - 1; i >= 0; --i) rem.push_back(i);
    }
    int count = rem.size();
    int idx = 0;
    int misses = 0;
    while (count > 3) {
        const int i0 = idx % count;
        const int i1 = (idx + 1) % count;
        const int i2 = (idx + 2) % count;
        const QPointF& A = poly[rem[i0]];
        const QPointF& B = poly[rem[i1]];
        const QPointF& C = poly[rem[i2]];
        const qreal cross = (B.x() - A.x()) * (C.y() - A.y()) - (B.y() - A.y()) * (C.x() - A.x());
        bool ear = cross > 1e-9;
        if (ear) {
            for (int j = 0; j < count; ++j) {
                if (j == i0 || j == i1 || j == i2) continue;
                if (pointInTri(poly[rem[j]], A, B, C)) { ear = false; break; }
            }
        }
        if (ear || misses > count) { // force-clip guarantees termination on degenerate input
            out << rem[i0] << rem[i1] << rem[i2];
            rem.removeAt(i1);
            --count;
            misses = 0;
        } else {
            ++idx;
            ++misses;
        }
    }
    out << rem[0] << rem[1] << rem[2];
    return out;
}

QPolygonF bridgeHoleIntoOutline(QPolygonF outline, const QPolygonF& holeIn) {
    if (holeIn.size() < 3) return outline;
    QPolygonF hole = holeIn;
    if (polygonSignedArea(hole) > 0.0) std::reverse(hole.begin(), hole.end()); // holes must be CW
    if (hole.size() >= 4 && pointsNear2D(hole.first(), hole.last())) hole.removeLast();
    if (outline.size() >= 4 && pointsNear2D(outline.first(), outline.last())) outline.removeLast();
    int hj = 0;
    for (int i = 1; i < hole.size(); ++i)
        if (hole[i].x() > hole[hj].x()) hj = i;
    const QPointF hp = hole[hj];
    int bestVert = -1;
    qreal bestX = std::numeric_limits<qreal>::max();
    const int on = outline.size();
    for (int i = 0; i < on; ++i) {
        const QPointF& a = outline[i];
        const QPointF& b = outline[(i + 1) % on];
        if ((a.y() > hp.y()) == (b.y() > hp.y())) continue;
        const qreal t = (hp.y() - a.y()) / (b.y() - a.y());
        const qreal xInt = a.x() + t * (b.x() - a.x());
        if (xInt < hp.x() - 1e-9) continue;
        if (xInt < bestX) {
            bestX = xInt;
            bestVert = (a.x() >= b.x()) ? i : (i + 1) % on;
        }
    }
    if (bestVert < 0) return outline;
    QPolygonF merged;
    merged.reserve(outline.size() + hole.size() + 3);
    for (int i = 0; i <= bestVert; ++i) merged << outline[i];
    for (int i = 0; i <= hole.size(); ++i) merged << hole[(hj + i) % hole.size()];
    for (int i = bestVert; i < on; ++i) merged << outline[i];
    return merged;
}

PCB3DView::TriMesh2D triangulateBoard(QPolygonF outer, const QList<QPolygonF>& holes) {
    PCB3DView::TriMesh2D tm;
    if (outer.size() < 3) return tm;
    if (polygonSignedArea(outer) < 0.0) std::reverse(outer.begin(), outer.end());
    if (outer.size() >= 4 && pointsNear2D(outer.first(), outer.last())) outer.removeLast();
    QPolygonF merged = outer;
    for (const QPolygonF& h : holes) merged = bridgeHoleIntoOutline(merged, h);
    tm.pts = merged;
    tm.idx = earClipTriangulate(merged);
    return tm;
}

void emitTriMeshFace(QVector<PCB3DView::Vertex>& out, const PCB3DView::TriMesh2D& tm,
                     float z, bool up) {
    for (int i = 0; i + 2 < tm.idx.size(); i += 3) {
        const QPointF& a = tm.pts[tm.idx[i]];
        const QPointF& b = tm.pts[tm.idx[i + 1]];
        const QPointF& c = tm.pts[tm.idx[i + 2]];
        const QVector3D va(a.x(), -a.y(), z);
        const QVector3D vb(b.x(), -b.y(), z);
        const QVector3D vc(c.x(), -c.y(), z);
        if (up) appendTri(out, va, vc, vb);
        else appendTri(out, va, vb, vc);
    }
}

// Simplify dense KiCad filled_polygon rings (collapsing micro arc chords & collinear vertices)
QPolygonF simplifyCopperPolygon(const QPolygonF& raw, qreal tolMm = 0.12) {
    const int n0 = raw.size();
    if (n0 < 4) return raw;
    const qreal tol2 = tolMm * tolMm;
    QPolygonF dedup;
    dedup.reserve(n0);
    dedup.append(raw[0]);
    for (int i = 1; i < n0; ++i) {
        const qreal dx = raw[i].x() - dedup.last().x();
        const qreal dy = raw[i].y() - dedup.last().y();
        if (dx * dx + dy * dy >= tol2) dedup.append(raw[i]);
    }
    if (dedup.size() >= 2) {
        const qreal dx = dedup.first().x() - dedup.last().x();
        const qreal dy = dedup.first().y() - dedup.last().y();
        if (dx * dx + dy * dy < tol2) dedup.removeLast();
    }
    const int n = dedup.size();
    if (n < 4) return dedup;
    QPolygonF out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        const QPointF& a = out.isEmpty() ? dedup.last() : out.last();
        const QPointF& b = dedup[i];
        const QPointF& c = dedup[(i + 1) % n];
        const qreal vx = c.x() - a.x();
        const qreal vy = c.y() - a.y();
        const qreal l2 = vx * vx + vy * vy;
        if (l2 < 1e-12) continue;
        const qreal area2 = std::abs((b.x() - a.x()) * vy - (b.y() - a.y()) * vx);
        if (area2 * area2 >= tol2 * l2) out.append(b);
    }
    return (out.size() >= 3) ? out : dedup;
}

// O(N) average spatial-grid accelerated ear-clipping for large KiCad copper zone polygons
PCB3DView::TriMesh2D triangulatePolygonFast(QPolygonF poly) {
    PCB3DView::TriMesh2D tm;
    if (poly.size() >= 4 && pointsNear2D(poly.first(), poly.last())) poly.removeLast();
    const int n = poly.size();
    if (n < 3) return tm;
    if (polygonSignedArea(poly) < 0.0) std::reverse(poly.begin(), poly.end());
    tm.pts = poly;
    if (n == 3) {
        tm.idx = {0, 1, 2};
        return tm;
    }

    qreal minX = poly[0].x(), maxX = minX, minY = poly[0].y(), maxY = minY;
    for (int i = 1; i < n; ++i) {
        minX = std::min(minX, poly[i].x());
        maxX = std::max(maxX, poly[i].x());
        minY = std::min(minY, poly[i].y());
        maxY = std::max(maxY, poly[i].y());
    }
    const qreal spanX = std::max(maxX - minX, 1e-6);
    const qreal spanY = std::max(maxY - minY, 1e-6);
    constexpr int kGrid = 24;
    const qreal invCellX = qreal(kGrid) / spanX;
    const qreal invCellY = qreal(kGrid) / spanY;
    auto cellIdx = [&](qreal x, qreal y) -> int {
        const int cx = std::clamp(int((x - minX) * invCellX), 0, kGrid - 1);
        const int cy = std::clamp(int((y - minY) * invCellY), 0, kGrid - 1);
        return cy * kGrid + cx;
    };

    QVector<int> prev(n), next(n);
    QVector<uint8_t> alive(n, 1);
    QVector<uint8_t> isReflex(n, 0);
    QVector<QVector<int>> grid(kGrid * kGrid);

    auto cross2 = [](const QPointF& a, const QPointF& b, const QPointF& c) -> qreal {
        return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
    };

    for (int i = 0; i < n; ++i) {
        prev[i] = (i == 0) ? (n - 1) : (i - 1);
        next[i] = (i == n - 1) ? 0 : (i + 1);
    }
    for (int i = 0; i < n; ++i) {
        if (cross2(poly[prev[i]], poly[i], poly[next[i]]) <= 1e-11) {
            isReflex[i] = 1;
            grid[cellIdx(poly[i].x(), poly[i].y())].append(i);
        }
    }

    auto ptInTriStrict = [&](const QPointF& p, const QPointF& a, const QPointF& b, const QPointF& c) -> bool {
        const qreal c1 = cross2(a, b, p);
        const qreal c2 = cross2(b, c, p);
        const qreal c3 = cross2(c, a, p);
        return (c1 >= -1e-9 && c2 >= -1e-9 && c3 >= -1e-9) &&
               (c1 > 1e-9 || c2 > 1e-9 || c3 > 1e-9);
    };

    auto isEar = [&](int i, bool relaxed) -> bool {
        const int pi = prev[i], ni = next[i];
        const QPointF& a = poly[pi];
        const QPointF& b = poly[i];
        const QPointF& c = poly[ni];
        if (cross2(a, b, c) <= (relaxed ? -1e-12 : 1e-11)) return false;
        if (relaxed) return true;
        const int cx0 = std::clamp(int((std::min({a.x(), b.x(), c.x()}) - minX) * invCellX), 0, kGrid - 1);
        const int cx1 = std::clamp(int((std::max({a.x(), b.x(), c.x()}) - minX) * invCellX), 0, kGrid - 1);
        const int cy0 = std::clamp(int((std::min({a.y(), b.y(), c.y()}) - minY) * invCellY), 0, kGrid - 1);
        const int cy1 = std::clamp(int((std::max({a.y(), b.y(), c.y()}) - minY) * invCellY), 0, kGrid - 1);
        for (int cy = cy0; cy <= cy1; ++cy) {
            for (int cx = cx0; cx <= cx1; ++cx) {
                const QVector<int>& cell = grid[cy * kGrid + cx];
                for (int r : cell) {
                    if (!alive[r] || !isReflex[r] || r == pi || r == i || r == ni) continue;
                    const QPointF& p = poly[r];
                    if (pointsNear2D(p, a) || pointsNear2D(p, b) || pointsNear2D(p, c)) continue;
                    if (ptInTriStrict(p, a, b, c)) return false;
                }
            }
        }
        return true;
    };

    tm.idx.reserve((n - 2) * 3);
    int remaining = n;
    int cur = 0;
    int misses = 0;
    bool relaxed = false;
    while (remaining > 3) {
        if (isEar(cur, relaxed)) {
            const int pi = prev[cur];
            const int ni = next[cur];
            if (std::abs(cross2(poly[pi], poly[cur], poly[ni])) > 1e-10) {
                tm.idx.append(pi);
                tm.idx.append(cur);
                tm.idx.append(ni);
            }
            alive[cur] = 0;
            next[pi] = ni;
            prev[ni] = pi;
            --remaining;
            // Re-evaluate reflex state of neighbors (reflex may become convex)
            if (isReflex[pi] && cross2(poly[prev[pi]], poly[pi], poly[next[pi]]) > 1e-11)
                isReflex[pi] = 0;
            if (isReflex[ni] && cross2(poly[prev[ni]], poly[ni], poly[next[ni]]) > 1e-11)
                isReflex[ni] = 0;
            cur = ni;
            misses = 0;
            relaxed = false;
        } else {
            cur = next[cur];
            ++misses;
            if (misses > remaining) {
                if (!relaxed) {
                    relaxed = true;
                    misses = 0;
                } else {
                    break;
                }
            }
        }
    }
    if (remaining == 3) {
        const int pi = prev[cur];
        const int ni = next[cur];
        if (std::abs(cross2(poly[pi], poly[cur], poly[ni])) > 1e-10) {
            tm.idx.append(pi);
            tm.idx.append(cur);
            tm.idx.append(ni);
        }
    }
    return tm;
}

void transformAabb(const QMatrix4x4& m, const QVector3D& bmin, const QVector3D& bmax,
                   QVector3D& obmin, QVector3D& obmax) {
    obmin = QVector3D(1e9f, 1e9f, 1e9f);
    obmax = QVector3D(-1e9f, -1e9f, -1e9f);
    for (int i = 0; i < 8; ++i) {
        const QVector3D c(i & 1 ? bmax.x() : bmin.x(),
                          i & 2 ? bmax.y() : bmin.y(),
                          i & 4 ? bmax.z() : bmin.z());
        const QVector3D w = (m * QVector4D(c, 1.0f)).toVector3D();
        obmin.setX(std::min(obmin.x(), w.x()));
        obmin.setY(std::min(obmin.y(), w.y()));
        obmin.setZ(std::min(obmin.z(), w.z()));
        obmax.setX(std::max(obmax.x(), w.x()));
        obmax.setY(std::max(obmax.y(), w.y()));
        obmax.setZ(std::max(obmax.z(), w.z()));
    }
}

} // namespace

PCB3DView::PCB3DView(QWidget* parent)
    : QOpenGLWidget(parent) {
    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setSamples(4); // MSAA
    fmt.setDepthBufferSize(24);
    fmt.setStencilBufferSize(8);
    setFormat(fmt);

    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);

    m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), -45.0f) *
                 QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), 45.0f);

    m_interactionTimer.setSingleShot(true);
    m_interactionTimer.setInterval(180);
    connect(&m_interactionTimer, &QTimer::timeout, this, [this]() {
        if (m_renderMode != RenderMode::Full) {
            m_renderMode = RenderMode::Full;
            update();
        }
    });
    m_cameraAnimTimer.setInterval(16);
    connect(&m_cameraAnimTimer, &QTimer::timeout, this, &PCB3DView::tickCameraAnimation);
    m_spinTimer.setInterval(16);
    connect(&m_spinTimer, &QTimer::timeout, this, &PCB3DView::tickSpinAnimation);
    m_inertiaTimer.setInterval(16);
    connect(&m_inertiaTimer, &QTimer::timeout, this, &PCB3DView::tickInertia);
    m_spaceMousePollTimer.setInterval(8);
    connect(&m_spaceMousePollTimer, &QTimer::timeout, this, &PCB3DView::pollSpaceMouse);

    m_hoverThrottle.start();
    m_frameTimer.start();
}

PCB3DView::~PCB3DView() {
    if (m_spnavClose && m_spaceMouseConnected) {
        m_spnavClose();
        m_spaceMouseConnected = false;
    }
    if (context() && context()->isValid()) {
        makeCurrent();
        if (m_vao.isCreated()) m_vao.destroy();
        if (m_staticVbo.isCreated()) m_staticVbo.destroy();
        if (m_staticEbo.isCreated()) m_staticEbo.destroy();
        m_shader.removeAllShaders();
        m_pickShader.removeAllShaders();
        m_shadowShader.removeAllShaders();
        m_bgShader.removeAllShaders();
        delete m_pickFbo;
        m_pickFbo = nullptr;
        delete m_shadowFbo;
        m_shadowFbo = nullptr;
        doneCurrent();
    } else {
        delete m_pickFbo;
        m_pickFbo = nullptr;
        delete m_shadowFbo;
        m_shadowFbo = nullptr;
    }
    m_shadowDirty = true;
}

void PCB3DView::setScene(QGraphicsScene* scene) {
    m_scene = scene;
    m_sceneDirty = true;
    update();
}

void PCB3DView::updateScene() {
    m_sceneDirty = true;
    update();
}

void PCB3DView::setShowSubstrate(bool enabled) { m_showSubstrate = enabled; m_shadowDirty = true; update(); }
void PCB3DView::setShowCopper(bool enabled) {
    m_showCopperTop = enabled;
    m_showCopperBottom = enabled;
    m_shadowDirty = true;
    update();
}
void PCB3DView::setShowTopCopper(bool enabled) { m_showCopperTop = enabled; m_shadowDirty = true; update(); }
void PCB3DView::setShowBottomCopper(bool enabled) { m_showCopperBottom = enabled; m_shadowDirty = true; update(); }
void PCB3DView::setShowSilkscreen(bool enabled) { m_showSilkscreen = enabled; update(); }
void PCB3DView::setShowComponents(bool enabled) { m_showComponents = enabled; m_shadowDirty = true; update(); }
void PCB3DView::setShowGrid(bool enabled) { m_showGrid = enabled; update(); }
void PCB3DView::setShowStats(bool enabled) { m_showStats = enabled; update(); }
void PCB3DView::setSelectedOnly(bool enabled) { m_selectedOnly = enabled; m_sceneDirty = true; update(); }
void PCB3DView::setNetFilter(const QString& netName) { m_netFilter = netName; m_sceneDirty = true; update(); }
void PCB3DView::setSelectedComponent(const QUuid& id) {
    if (m_selectedId == id) return;
    m_selectedId = id;
    if (!id.isNull()) {
        for (const PickProxy& p : m_pickProxies) {
            if (p.id == id) {
                m_highlightedNet = p.primaryNet;
                break;
            }
        }
    }
    update();
}
void PCB3DView::setHighlightedNet(const QString& netName) {
    if (m_highlightedNet == netName) return;
    m_highlightedNet = netName;
    update();
}

void PCB3DView::setClipPlane(int axis, float normalizedPos, bool invert) {
    const int clampedAxis = std::clamp(axis, 0, 3);
    const float clampedPos = std::clamp(normalizedPos, 0.0f, 1.0f);
    if (m_clipAxis == clampedAxis && std::abs(m_clipPos - clampedPos) < 1e-5f && m_clipInvert == invert)
        return;
    m_clipAxis = clampedAxis;
    m_clipPos = clampedPos;
    m_clipInvert = invert;
    m_shadowDirty = true;
    update();
}

void PCB3DView::setDrcViolations(const QList<DRCViolation>& violations) {
    m_drcViolations = violations;
    update();
}

void PCB3DView::setShowDrcMarkers(bool show) {
    if (m_showDrcMarkers == show) return;
    m_showDrcMarkers = show;
    update();
}
void PCB3DView::setEnhancedLighting(bool enabled) { m_enhancedLighting = enabled; update(); }

void PCB3DView::setOrthographic(bool enabled) {
    if (m_orthographic == enabled) return;
    m_orthographic = enabled;
    updateProjectionMatrix();
    update();
}

void PCB3DView::setExplodeAmount(float mm) {
    const float clamped = std::clamp(mm, 0.0f, 50.0f);
    if (std::abs(m_explodeAmount - clamped) < 1e-6f) return;
    m_explodeAmount = clamped;
    m_shadowDirty = true;
    update();
}

void PCB3DView::setSoldermaskColor(const QColor& color) {
    if (!color.isValid()) return;
    m_soldermaskColor = color;
    update();
}
void PCB3DView::setCopperTopColor(const QColor& color) {
    if (!color.isValid()) return;
    m_copperTopColor = color;
    update();
}
void PCB3DView::setCopperBottomColor(const QColor& color) {
    if (!color.isValid()) return;
    m_copperBottomColor = color;
    update();
}
void PCB3DView::setComponentColor(const QColor& color) {
    if (!color.isValid()) return;
    m_componentColor = color;
    update();
}
void PCB3DView::setSilkscreenColor(const QColor& color) {
    if (!color.isValid()) return;
    m_silkscreenColor = color;
    update();
}
void PCB3DView::setSurfaceFinish(SurfaceFinish finish) {
    if (m_surfaceFinish == finish) return;
    m_surfaceFinish = finish;
    update();
}
void PCB3DView::setEnvironmentPreset(EnvironmentPreset preset) {
    if (m_envPreset == preset) return;
    m_envPreset = preset;
    update();
}
void PCB3DView::setLightAzimuth(float degrees) {
    float wrapped = std::fmod(degrees, 360.0f);
    if (wrapped < 0.0f) wrapped += 360.0f;
    m_lightAzimuthDeg = wrapped;
    m_shadowDirty = true;
    update();
}
void PCB3DView::setLightElevation(float degrees) {
    m_lightElevationDeg = std::clamp(degrees, 15.0f, 85.0f);
    m_shadowDirty = true;
    update();
}
void PCB3DView::setExposure(float exposure) {
    m_exposure = std::clamp(exposure, 0.50f, 2.20f);
    update();
}
void PCB3DView::setBackdropEnabled(bool enabled) {
    m_backdropEnabled = enabled;
    update();
}
void PCB3DView::applyBoardFinishPreset(const QString& presetName) {
    if (presetName == "Matte Black (ENIG)") {
        m_soldermaskColor = QColor(28, 31, 36);
        m_silkscreenColor = QColor(242, 245, 248);
        m_surfaceFinish = SurfaceFinish::ENIGGold;
        m_activeFinishLabel = QStringLiteral("Black ENIG");
    } else if (presetName == "Royal Blue (HASL)") {
        m_soldermaskColor = QColor(24, 72, 142);
        m_silkscreenColor = QColor(246, 248, 250);
        m_surfaceFinish = SurfaceFinish::HASLSilver;
        m_activeFinishLabel = QStringLiteral("Blue HASL");
    } else if (presetName == "Crimson Red (ENIG)") {
        m_soldermaskColor = QColor(156, 30, 38);
        m_silkscreenColor = QColor(248, 248, 248);
        m_surfaceFinish = SurfaceFinish::ENIGGold;
        m_activeFinishLabel = QStringLiteral("Red ENIG");
    } else if (presetName == "Arctic White (HASL)") {
        m_soldermaskColor = QColor(232, 236, 240);
        m_silkscreenColor = QColor(34, 40, 48);
        m_surfaceFinish = SurfaceFinish::HASLSilver;
        m_activeFinishLabel = QStringLiteral("White HASL");
    } else if (presetName == "OSHPark Purple (ENIG)") {
        m_soldermaskColor = QColor(74, 38, 118);
        m_silkscreenColor = QColor(246, 246, 248);
        m_surfaceFinish = SurfaceFinish::ENIGGold;
        m_activeFinishLabel = QStringLiteral("Purple ENIG");
    } else if (presetName == "Polyimide Flex (Gold)") {
        m_soldermaskColor = QColor(186, 122, 28);
        m_silkscreenColor = QColor(250, 248, 242);
        m_surfaceFinish = SurfaceFinish::ENIGGold;
        m_activeFinishLabel = QStringLiteral("Flex Gold");
    } else {
        m_soldermaskColor = QColor(32, 116, 68);
        m_silkscreenColor = QColor(245, 245, 245);
        m_surfaceFinish = SurfaceFinish::ENIGGold;
        m_activeFinishLabel = QStringLiteral("Green ENIG");
    }
    update();
}
void PCB3DView::setComponentAlpha(float alpha) {
    m_componentAlpha = std::clamp(alpha, 0.0f, 1.0f);
    update();
}

void PCB3DView::setZoomDistance(float distance) {
    const float clamped = std::clamp(distance, 20.0f, 2000.0f);
    const float newZoom = -clamped;
    if (std::abs(m_zoom - newZoom) < 1e-3f) return;
    m_cameraAnimTimer.stop();
    m_zoom = newZoom;
    Q_EMIT zoomDistanceChanged(clamped);
    update();
}

void PCB3DView::setMeasureMode(bool enabled) {
    m_measureMode = enabled;
    if (!enabled) clearMeasurement();
    update();
}

void PCB3DView::clearMeasurement() {
    m_measureHasFirst = false;
    m_measureHasSecond = false;
    emit measurementUpdated(-1.0);
    update();
}

bool PCB3DView::setSpaceMouseEnabled(bool enabled) {
    m_spaceMouseEnabled = enabled;
    if (!enabled) {
        m_spaceMousePollTimer.stop();
        return true;
    }
    if (!m_spaceMouseConnected) {
        if (!m_spaceMouseLib.isLoaded()) {
#ifdef Q_OS_WIN
            m_spaceMouseLib.setFileName("siapp.dll");
            if (!m_spaceMouseLib.load()) {
                m_spaceMouseLib.setFileName("siapp");
                m_spaceMouseLib.load();
            }
#elif defined(Q_OS_MACOS)
            m_spaceMouseLib.setFileName("libspnav.dylib");
            if (!m_spaceMouseLib.load()) {
                m_spaceMouseLib.setFileName("libspnav");
                m_spaceMouseLib.load();
            }
#else
            m_spaceMouseLib.setFileName("libspnav.so.0");
            if (!m_spaceMouseLib.load()) {
                m_spaceMouseLib.setFileName("libspnav.so");
                m_spaceMouseLib.load();
            }
#endif
        }
        if (!m_spaceMouseLib.isLoaded()) return false;
        m_spnavOpen = reinterpret_cast<int (*)()>(m_spaceMouseLib.resolve("spnav_open"));
        m_spnavClose = reinterpret_cast<int (*)()>(m_spaceMouseLib.resolve("spnav_close"));
        m_spnavPollEvent = reinterpret_cast<int (*)(void*)>(m_spaceMouseLib.resolve("spnav_poll_event"));
        if (!m_spnavOpen || !m_spnavClose || !m_spnavPollEvent) return false;
        if (m_spnavOpen() == -1) return false;
        m_spaceMouseConnected = true;
    }
    m_spaceMousePollTimer.start();
    return true;
}

void PCB3DView::setSubstrateAlpha(float alpha) {
    m_substrateAlpha = std::clamp(alpha, 0.05f, 1.0f);
    update();
}

void PCB3DView::setSoldermaskAlpha(float alpha) {
    m_soldermaskAlpha = std::clamp(alpha, 0.05f, 1.0f);
    update();
}

void PCB3DView::resetCamera() {
    m_inertiaTimer.stop();
    m_velYaw = m_velPitch = 0.0f;
    m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), -45.0f) *
                 QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), 45.0f);
    const QVector3D center = (m_boundsMin + m_boundsMax) * 0.5f;
    const QVector3D rc = m_rotation.rotatedVector(center);
    m_pan = QVector3D(-rc.x(), -rc.y(), 0.0f);
    m_zoom = -300.0f;
    m_cameraAnimTimer.stop();
    m_cameraAnimT = 1.0f;
    Q_EMIT zoomDistanceChanged(-m_zoom);
    update();
}

void PCB3DView::fitBoard() {
    if (m_sceneDirty && m_scene && isValid() && m_glSupported && m_vao.isCreated() && context() && context()->isValid()) {
        makeCurrent();
        rebuildSceneCache();
        doneCurrent();
    }
    const float dx = m_boundsMax.x() - m_boundsMin.x();
    const float dy = m_boundsMax.y() - m_boundsMin.y();
    if (dx <= 1e-3f && dy <= 1e-3f) {
        resetCamera();
        return;
    }
    const float aspect = float(std::max(1, width())) / float(std::max(1, height()));
    const float distV = (dy * 0.5f + 4.0f) / 0.4142f;
    const float distH = (dx * 0.5f + 4.0f) / (0.4142f * std::max(0.6f, aspect));
    const float dist = std::clamp(std::max(distV, distH) * 0.92f, 35.0f, 2000.0f);
    const QVector3D center = (m_boundsMin + m_boundsMax) * 0.5f;
    const QVector3D rc = m_rotation.rotatedVector(center);
    const QVector3D targetPan(-rc.x(), -rc.y(), -rc.z());
    startCameraTransition(m_rotation, -dist, targetPan);
}

void PCB3DView::focusComponent(const QUuid& id) {
    for (const ComponentDraw& cd : m_componentDraws) {
        if (cd.id != id) continue;
        const QVector3D center = (cd.wbmin + cd.wbmax) * 0.5f;
        const QVector3D rc = m_rotation.rotatedVector(center);
        QVector3D pan = m_pan;
        pan.setX(-rc.x());
        pan.setY(-rc.y());
        const float extent = (cd.wbmax - cd.wbmin).length() * 0.5f + 20.0f;
        const float dist = std::clamp(extent / 0.4142f, 60.0f, 2000.0f);
        startCameraTransition(m_rotation, -dist, pan);
        return;
    }
}

void PCB3DView::setViewPreset(const QString& preset) {
    const QString p = preset.toLower();
    if (p != "spin cw" && p != "spin ccw") {
        m_spinTimer.stop();
        m_spinSpeedDeg = 0.0f;
    }
    const float bdx = m_boundsMax.x() - m_boundsMin.x();
    const float bdy = m_boundsMax.y() - m_boundsMin.y();
    const bool hasBounds = (bdx > 1e-3f || bdy > 1e-3f);
    const QVector3D center = hasBounds ? ((m_boundsMin + m_boundsMax) * 0.5f) : QVector3D(0, 0, 0);
    const float vpAspect = float(std::max(1, width())) / float(std::max(1, height()));
    const float fitDist = hasBounds
        ? std::clamp(std::max((bdy * 0.5f + 4.0f) / 0.4142f,
                              (bdx * 0.5f + 4.0f) / (0.4142f * std::max(0.6f, vpAspect))) * 0.95f,
                     35.0f, 2000.0f)
        : 260.0f;
    auto panFor = [&](const QQuaternion& q) -> QVector3D {
        if (!hasBounds) return m_pan;
        const QVector3D rc = q.rotatedVector(center);
        return QVector3D(-rc.x(), -rc.y(), -rc.z());
    };

    if (p == "top") {
        const QQuaternion q;
        startCameraTransition(q, -fitDist, panFor(q));
    } else if (p == "bottom") {
        const QQuaternion q = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), 180.0f);
        startCameraTransition(q, -fitDist, panFor(q));
    } else if (p == "front") {
        const QQuaternion q = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), -90.0f);
        startCameraTransition(q, -fitDist * 1.1f, panFor(q));
    } else if (p == "back") {
        const QQuaternion q = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), 90.0f) *
                              QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), 180.0f);
        startCameraTransition(q, -fitDist * 1.1f, panFor(q));
    } else if (p == "flip board") {
        m_cameraAnimTimer.stop();
        const QQuaternion target =
            QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), 180.0f) * m_rotation;
        startCameraTransition(target, m_zoom, panFor(target));
    } else if (p == "spin cw") {
        m_cameraAnimTimer.stop();
        m_spinSpeedDeg = 0.7f;
        if (!m_spinTimer.isActive()) m_spinTimer.start();
    } else if (p == "spin ccw") {
        m_cameraAnimTimer.stop();
        m_spinSpeedDeg = -0.7f;
        if (!m_spinTimer.isActive()) m_spinTimer.start();
    } else if (p == "spin stop") {
        m_spinTimer.stop();
        m_spinSpeedDeg = 0.0f;
    } else {
        startCameraTransition(
            QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), -45.0f) *
            QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), 45.0f),
            -300.0f, m_pan);
    }
}

void PCB3DView::initializeGL() {
    initializeOpenGLFunctions();

    const QSurfaceFormat f = format();
    m_glSupported = (f.majorVersion() > 3) || (f.majorVersion() == 3 && f.minorVersion() >= 3);
    if (!m_glSupported) {
        qWarning() << "PCB3DView: OpenGL 3.3 core required, got"
                   << f.majorVersion() << "." << f.minorVersion();
        return;
    }

    glClearColor(0.11f, 0.14f, 0.18f, 1.0f);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    initShaders();
    initPickShader();
    initShadowMap();
    initBackdropShader();

    const bool vaoOk = m_vao.create();
    const bool vboOk = m_staticVbo.create();
    if (vboOk) m_staticVbo.setUsagePattern(QOpenGLBuffer::StaticDraw);
    const bool eboOk = m_staticEbo.create();
    if (eboOk) m_staticEbo.setUsagePattern(QOpenGLBuffer::StaticDraw);

    if (!m_shader.isLinked() || !vaoOk || !vboOk || !eboOk) {
        qWarning() << "PCB3DView: OpenGL resource initialization failed"
                   << "(shaderLinked=" << m_shader.isLinked()
                   << "vao=" << vaoOk << "vbo=" << vboOk << "ebo=" << eboOk << ")";
        m_glSupported = false;
        return;
    }
    checkGl("initializeGL");
}

void PCB3DView::initShadowMap() {
    m_shadowShader.removeAllShaders();
    if (!m_shadowShader.addShaderFromSourceCode(QOpenGLShader::Vertex, R"(
        #version 330 core
        layout(location = 0) in vec3 aPos;
        uniform mat4 uModel;
        uniform mat4 uShadowViewProj;
        uniform float uExplodeOffset;
        uniform vec4 uClipPlane;
        void main() {
            vec4 wp = uModel * vec4(aPos, 1.0);
            wp.z += uExplodeOffset;
            gl_ClipDistance[0] = dot(wp.xyz, uClipPlane.xyz) + uClipPlane.w;
            gl_Position = uShadowViewProj * wp;
        }
    )")) {
        qWarning() << "PCB3DView: shadow vertex shader failed:" << m_shadowShader.log();
    }
    if (!m_shadowShader.addShaderFromSourceCode(QOpenGLShader::Fragment, R"(
        #version 330 core
        out vec4 FragDepth;
        void main() {
            float d = gl_FragCoord.z;
            FragDepth = vec4(d, d, d, 1.0);
        }
    )")) {
        qWarning() << "PCB3DView: shadow fragment shader failed:" << m_shadowShader.log();
    }
    if (!m_shadowShader.link()) qWarning() << "PCB3DView: shadow link failed:" << m_shadowShader.log();

    delete m_shadowFbo;
    m_shadowFbo = nullptr;

    QOpenGLFramebufferObjectFormat format;
    format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
    format.setInternalTextureFormat(GL_RGBA32F);
    m_shadowFbo = new QOpenGLFramebufferObject(2048, 2048, format);
    if (!m_shadowFbo->isValid()) {
        format.setInternalTextureFormat(GL_RGBA16F);
        delete m_shadowFbo;
        m_shadowFbo = new QOpenGLFramebufferObject(2048, 2048, format);
    }
    if (!m_shadowFbo->isValid()) {
        format.setInternalTextureFormat(GL_RGBA8);
        delete m_shadowFbo;
        m_shadowFbo = new QOpenGLFramebufferObject(1024, 1024, format);
    }
    if (!m_shadowFbo->isValid()) {
        qWarning() << "PCB3DView: shadow FBO incomplete; shadows disabled";
        delete m_shadowFbo;
        m_shadowFbo = nullptr;
    }
}

QVector3D PCB3DView::currentLightPosition() const {
    const float dx = m_boundsMax.x() - m_boundsMin.x();
    const float dy = m_boundsMax.y() - m_boundsMin.y();
    const bool hasBounds = (dx > 1e-3f || dy > 1e-3f);
    const QVector3D target = hasBounds ? ((m_boundsMin + m_boundsMax) * 0.5f) : QVector3D(0, 0, 0);
    const float radius = hasBounds ? std::max(180.0f, std::max(dx, dy) * 2.4f) : 580.0f;
    const float az = qDegreesToRadians(m_lightAzimuthDeg);
    const float el = qDegreesToRadians(m_lightElevationDeg);
    const float cEl = std::cos(el);
    return target + QVector3D(radius * cEl * std::cos(az),
                              radius * cEl * std::sin(az),
                              radius * std::sin(el));
}

QMatrix4x4 PCB3DView::currentShadowMatrix() const {
    const float dx = m_boundsMax.x() - m_boundsMin.x();
    const float dy = m_boundsMax.y() - m_boundsMin.y();
    const bool hasBounds = (dx > 1e-3f || dy > 1e-3f);
    const QVector3D target = hasBounds ? ((m_boundsMin + m_boundsMax) * 0.5f) : QVector3D(0, 0, 0);
    const float halfExt = hasBounds ? std::max(60.0f, std::max(dx, dy) * 0.75f) : 250.0f;
    const QVector3D lightPos = currentLightPosition();
    QMatrix4x4 view;
    view.lookAt(lightPos, target, QVector3D(0, 0, 1));
    QMatrix4x4 proj;
    proj.ortho(-halfExt, halfExt, -halfExt, halfExt, 10.0f, halfExt * 8.0f);
    return proj * view;
}

void PCB3DView::initBackdropShader() {
    m_bgShader.removeAllShaders();
    m_bgShader.addShaderFromSourceCode(QOpenGLShader::Vertex, R"(
        #version 330 core
        out vec2 vUv;
        void main() {
            vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                            (gl_VertexID == 2) ? 3.0 : -1.0);
            vUv = pos * 0.5 + 0.5;
            gl_Position = vec4(pos, 0.9999, 1.0);
        }
    )");
    m_bgShader.addShaderFromSourceCode(QOpenGLShader::Fragment, R"(
        #version 330 core
        in vec2 vUv;
        uniform vec3 uBgTop;
        uniform vec3 uBgBottom;
        uniform vec3 uSpotColor;
        out vec4 FragColor;
        void main() {
            float t = smoothstep(0.0, 1.0, vUv.y);
            vec3 base = mix(uBgBottom, uBgTop, t);
            float dist = length((vUv - vec2(0.5, 0.48)) * vec2(1.25, 1.0));
            float spot = exp(-dist * dist * 3.2);
            vec3 col = base + uSpotColor * spot;
            FragColor = vec4(col, 1.0);
        }
    )");
    if (!m_bgShader.link()) {
        qWarning() << "PCB3DView: backdrop shader link failed:" << m_bgShader.log();
    }
}

void PCB3DView::drawBackdrop() {
    if (!m_backdropEnabled || !m_bgShader.isLinked()) return;
    QVector3D bgTop(0.07f, 0.10f, 0.15f);
    QVector3D bgBottom(0.14f, 0.19f, 0.27f);
    QVector3D spot(0.06f, 0.09f, 0.13f);
    switch (m_envPreset) {
    case EnvironmentPreset::CleanLight:
        bgTop = QVector3D(0.84f, 0.88f, 0.93f);
        bgBottom = QVector3D(0.95f, 0.96f, 0.98f);
        spot = QVector3D(0.05f, 0.05f, 0.06f);
        break;
    case EnvironmentPreset::Blueprint:
        bgTop = QVector3D(0.03f, 0.08f, 0.16f);
        bgBottom = QVector3D(0.07f, 0.17f, 0.31f);
        spot = QVector3D(0.04f, 0.10f, 0.18f);
        break;
    case EnvironmentPreset::WarmBench:
        bgTop = QVector3D(0.09f, 0.08f, 0.07f);
        bgBottom = QVector3D(0.18f, 0.15f, 0.12f);
        spot = QVector3D(0.08f, 0.06f, 0.04f);
        break;
    case EnvironmentPreset::Darkroom:
        bgTop = QVector3D(0.03f, 0.04f, 0.06f);
        bgBottom = QVector3D(0.08f, 0.10f, 0.14f);
        spot = QVector3D(0.05f, 0.07f, 0.10f);
        break;
    case EnvironmentPreset::StudioDark:
    default:
        break;
    }
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    m_bgShader.bind();
    m_bgShader.setUniformValue("uBgTop", bgTop);
    m_bgShader.setUniformValue("uBgBottom", bgBottom);
    m_bgShader.setUniformValue("uSpotColor", spot);
    QOpenGLVertexArrayObject::Binder vaoBinder(&m_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    m_bgShader.release();
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

void PCB3DView::resizeGL(int w, int h) {
    Q_UNUSED(w)
    Q_UNUSED(h)
    updateProjectionMatrix();
}

void PCB3DView::paintGL() {
    if (!m_glSupported) {
        QPainter p(this);
        p.fillRect(rect(), QColor(16, 21, 27));
        p.setPen(QColor(220, 230, 240));
        p.drawText(rect(), Qt::AlignCenter,
                   QStringLiteral("OpenGL 3.3 (core profile) is required for the 3D viewer.\n"
                                  "Please update your graphics drivers."));
        return;
    }

    // Flush any stale GL errors from Qt window/context state transitions
    while (glGetError() != GL_NO_ERROR);

    if (m_frameEmaMs > 33.0f) m_quality = 1;
    else if (m_frameEmaMs < 20.0f) m_quality = 0;

    if (m_sceneDirty) rebuildSceneCache();

    // Measure actual GPU render work time for this frame (excluding one-time scene rebuilds)
    QElapsedTimer paintWorkTimer;
    paintWorkTimer.start();
    updateProjectionMatrix();

    m_frameGraph.push_back(m_frameEmaMs);
    if (m_frameGraph.size() > 120) m_frameGraph.removeFirst();

    const QMatrix4x4 vp = m_projection * currentViewMatrix();
    m_frustum = extractFrustum(vp);

    const QMatrix4x4 shadowVP = currentShadowMatrix();
    const Frustum lightFrustum = extractFrustum(shadowVP);

    QVector4D clipPlane(0.0f, 0.0f, 0.0f, 1.0f);
    if (m_clipAxis >= 1 && m_clipAxis <= 3) {
        const float sign = m_clipInvert ? 1.0f : -1.0f;
        if (m_clipAxis == 1) {
            const float cutX = m_boundsMin.x() + (m_boundsMax.x() - m_boundsMin.x()) * m_clipPos;
            clipPlane = QVector4D(sign, 0.0f, 0.0f, -sign * cutX);
        } else if (m_clipAxis == 2) {
            const float cutY = m_boundsMin.y() + (m_boundsMax.y() - m_boundsMin.y()) * m_clipPos;
            clipPlane = QVector4D(0.0f, sign, 0.0f, -sign * cutY);
        } else {
            const float zLo = m_boundsMin.z() - m_explodeAmount;
            const float zHi = m_boundsMax.z() + m_explodeAmount;
            const float cutZ = zLo + (zHi - zLo) * m_clipPos;
            clipPlane = QVector4D(0.0f, 0.0f, sign, -sign * cutZ);
        }
    }
    if (m_clipAxis != 0) glEnable(GL_CLIP_DISTANCE0);
    else glDisable(GL_CLIP_DISTANCE0);

    // Pass 1: cached shadow map (only re-rendered when geometry, explode, clip, or layer visibility changes)
    if (m_shadowDirty && m_shadowFbo && m_shadowFbo->isValid()) {
        m_shadowFbo->bind();
        glViewport(0, 0, m_shadowFbo->width(), m_shadowFbo->height());
        glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glCullFace(GL_FRONT);
        m_shadowShader.bind();
        m_shadowShader.setUniformValue("uShadowViewProj", shadowVP);
        m_shadowShader.setUniformValue("uClipPlane", clipPlane);
        QOpenGLVertexArrayObject::Binder vaoBinder(&m_vao);
        if (!m_batches.isEmpty() && m_totalTriangles > 0 && m_staticVbo.bind() && m_staticEbo.bind()) {
            m_shadowShader.enableAttributeArray(0);
            m_shadowShader.setAttributeBuffer(0, GL_FLOAT, 0, 3, sizeof(Vertex));
            for (const GpuBatch& b : m_batches) {
                if (!b.castShadow || b.indexCount <= 0 || !batchVisible(b)) continue;
                const float expOff = b.explodeFactor * m_explodeAmount;
                const QVector3D ebmin(b.bmin.x(), b.bmin.y(), b.bmin.z() + expOff);
                const QVector3D ebmax(b.bmax.x(), b.bmax.y(), b.bmax.z() + expOff);
                if (m_enableFrustumCulling && !lightFrustum.intersectsAabb(ebmin, ebmax)) continue;
                QMatrix4x4 model;
                if (b.componentIndex >= 0)
                    model = m_componentDraws[b.componentIndex].placement;
                m_shadowShader.setUniformValue("uModel", model);
                m_shadowShader.setUniformValue("uExplodeOffset", expOff);
                glDrawElements(GL_TRIANGLES, b.indexCount, GL_UNSIGNED_INT,
                               reinterpret_cast<const void*>(uintptr_t(b.indexFirst) * sizeof(uint32_t)));
            }
            m_shadowShader.disableAttributeArray(0);
            m_staticEbo.release();
            m_staticVbo.release();
        }
        m_shadowShader.release();
        m_shadowFbo->release();
        m_shadowDirty = false;
    }

    // Pass 2: main render
    glViewport(0, 0, std::max(1, int(width() * devicePixelRatioF())),
               std::max(1, int(height() * devicePixelRatioF())));
    if (m_backdropEnabled) {
        glClearColor(0.11f, 0.14f, 0.18f, 1.0f);
    } else {
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    drawBackdrop();
    glEnable(GL_DEPTH_TEST);

    const QMatrix4x4 view = currentViewMatrix();
    QVector3D keyColor(1.00f, 0.99f, 0.96f);
    QVector3D fillColor(0.72f, 0.84f, 1.00f);
    QVector3D rimColor(0.80f, 0.92f, 1.00f);
    float ambientBoost = 1.0f;
    switch (m_envPreset) {
    case EnvironmentPreset::CleanLight:
        keyColor = QVector3D(1.02f, 1.02f, 1.00f);
        fillColor = QVector3D(0.92f, 0.95f, 1.00f);
        rimColor = QVector3D(0.96f, 0.98f, 1.00f);
        ambientBoost = 1.35f;
        break;
    case EnvironmentPreset::Blueprint:
        keyColor = QVector3D(0.92f, 0.98f, 1.05f);
        fillColor = QVector3D(0.45f, 0.78f, 1.00f);
        rimColor = QVector3D(0.35f, 0.88f, 1.00f);
        ambientBoost = 1.05f;
        break;
    case EnvironmentPreset::WarmBench:
        keyColor = QVector3D(1.08f, 0.95f, 0.80f);
        fillColor = QVector3D(0.76f, 0.82f, 0.94f);
        rimColor = QVector3D(1.00f, 0.86f, 0.68f);
        ambientBoost = 1.05f;
        break;
    case EnvironmentPreset::Darkroom:
        keyColor = QVector3D(1.12f, 1.12f, 1.15f);
        fillColor = QVector3D(0.36f, 0.44f, 0.58f);
        rimColor = QVector3D(0.78f, 0.90f, 1.05f);
        ambientBoost = 0.78f;
        break;
    case EnvironmentPreset::StudioDark:
    default:
        break;
    }

    m_shader.bind();
    m_shader.setUniformValue("uView", view);
    m_shader.setUniformValue("uProj", m_projection);
    m_shader.setUniformValue("uShadowVP", shadowVP);
    m_shader.setUniformValue("uClipPlane", clipPlane);
    m_shader.setUniformValue("uLightPos", currentLightPosition());
    m_shader.setUniformValue("uCamPos", QVector3D(0.0f, 0.0f, -m_zoom));
    m_shader.setUniformValue("uKeyColor", keyColor);
    m_shader.setUniformValue("uFillColor", fillColor);
    m_shader.setUniformValue("uRimColor", rimColor);
    m_shader.setUniformValue("uExposure", m_exposure);
    m_shader.setUniformValue("uAmbientBoost", ambientBoost);
    m_shader.setUniformValue("uEnhanced", m_enhancedLighting ? 1 : 0);
    const int effectiveQuality = (m_renderMode == RenderMode::Fast || m_cameraAnimTimer.isActive() || m_quality == 1) ? 1 : 0;
    m_shader.setUniformValue("uQuality", effectiveQuality);

    const bool hasShadows = (m_shadowFbo && m_shadowFbo->isValid());
    m_shader.setUniformValue("uHasShadowMap", hasShadows ? 1 : 0);
    if (hasShadows) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_shadowFbo->texture());
        m_shader.setUniformValue("uShadowMap", 0);
    }

    QOpenGLVertexArrayObject::Binder mainVaoBinder(&m_vao);
    if (!m_batches.isEmpty() && m_totalTriangles > 0 && m_staticVbo.bind() && m_staticEbo.bind()) {
        m_shader.enableAttributeArray(0);
        m_shader.enableAttributeArray(1);
        m_shader.setAttributeBuffer(0, GL_FLOAT, 0, 3, sizeof(Vertex));
        m_shader.setAttributeBuffer(1, GL_FLOAT, offsetof(Vertex, nrm), 3, sizeof(Vertex));
        static const QMatrix3x3 kIdentityNormal;
        bool blendOn = false;
        for (const GpuBatch& b : m_batches) {
            if (b.indexCount <= 0 || !batchVisible(b)) continue;
            const float expOff = b.explodeFactor * m_explodeAmount;
            const QVector3D ebmin(b.bmin.x(), b.bmin.y(), b.bmin.z() + expOff);
            const QVector3D ebmax(b.bmax.x(), b.bmax.y(), b.bmax.z() + expOff);
            if (m_enableFrustumCulling && !m_frustum.intersectsAabb(ebmin, ebmax)) continue;
            QMatrix4x4 model;
            MaterialKind mat = b.material;
            float alpha = 1.0f;
            bool hovered = false;
            switch (b.layer) {
            case LayerFlag::Substrate: alpha = m_soldermaskAlpha; break;
            case LayerFlag::Dielectric: alpha = std::clamp(m_substrateAlpha * 0.85f, 0.2f, 0.95f); break;
            case LayerFlag::CopperInner: alpha = 0.95f; break;
            case LayerFlag::Component: alpha = std::clamp(m_componentAlpha, 0.0f, 1.0f); break;
            default: break;
            }
            if (b.componentIndex >= 0) {
                const ComponentDraw& cd = m_componentDraws[b.componentIndex];
                model = cd.placement;
                hovered = (cd.id == m_hoverId);
                if (m_collidedComponents.contains(cd.id)) {
                    mat = MaterialKind::Collision;
                    alpha = 1.0f;
                } else {
                    alpha = std::clamp(cd.alpha * m_componentAlpha, 0.0f, 1.0f);
                }
            }
            const bool needBlend = (alpha < 0.999f);
            if (needBlend != blendOn) {
                if (needBlend) glEnable(GL_BLEND);
                else glDisable(GL_BLEND);
                blendOn = needBlend;
            }
            applyMaterial(mat, alpha, hovered);
            m_shader.setUniformValue("uModel", model);
            m_shader.setUniformValue("uNormalMatrix",
                                     b.componentIndex >= 0 ? model.normalMatrix() : kIdentityNormal);
            m_shader.setUniformValue("uExplodeOffset", expOff);
            glDrawElements(GL_TRIANGLES, b.indexCount, GL_UNSIGNED_INT,
                           reinterpret_cast<const void*>(uintptr_t(b.indexFirst) * sizeof(uint32_t)));
        }
        m_shader.disableAttributeArray(0);
        m_shader.disableAttributeArray(1);
        m_staticEbo.release();
        m_staticVbo.release();
    }
    m_shader.release();
    if (m_clipAxis != 0) glDisable(GL_CLIP_DISTANCE0);
    checkGl("paintGL");

    // Overlays (single QPainter pass)
    {
        QPainter p(this);
        drawVignetteOverlay(p);
        drawGridOverlay(p);
        drawAxisTriadOverlay(p);
        drawHudOverlay(p);
        drawMeasurementOverlay(p);
        drawHoverOverlay(p);
        const float workMs = std::clamp(float(paintWorkTimer.nsecsElapsed()) * 1e-6f, 0.05f, 250.0f);
        m_frameEmaMs = (m_frameGraph.size() <= 1) ? workMs : (m_frameEmaMs * 0.85f + workMs * 0.15f);
        if (!m_frameGraph.isEmpty()) m_frameGraph.last() = m_frameEmaMs;
        if (m_showStats) drawStatsOverlay(p);
    }
}

void PCB3DView::initShaders() {
    m_shader.removeAllShaders();
    if (!m_shader.addShaderFromSourceCode(QOpenGLShader::Vertex, R"(
        #version 330 core
        layout(location = 0) in vec3 aPos;
        layout(location = 1) in vec3 aNrm;
        uniform mat4 uModel;
        uniform mat3 uNormalMatrix;
        uniform mat4 uView;
        uniform mat4 uProj;
        uniform mat4 uShadowVP;
        uniform float uExplodeOffset;
        uniform vec4 uClipPlane;
        out vec3 vWorldPos;
        out vec3 vNormal;
        out vec4 vShadowPos;
        void main() {
            vec4 wp = uModel * vec4(aPos, 1.0);
            wp.z += uExplodeOffset;
            gl_ClipDistance[0] = dot(wp.xyz, uClipPlane.xyz) + uClipPlane.w;
            vWorldPos = wp.xyz;
            vNormal = uNormalMatrix * aNrm;
            vShadowPos = uShadowVP * wp;
            gl_Position = uProj * uView * wp;
        }
    )")) {
        qWarning() << "PCB3DView: main vertex shader failed:" << m_shader.log();
    }
    if (!m_shader.addShaderFromSourceCode(QOpenGLShader::Fragment, R"(
        #version 330 core
        in vec3 vWorldPos;
        in vec3 vNormal;
        in vec4 vShadowPos;
        uniform vec3 uCamPos;
        uniform vec3 uLightPos;
        uniform vec3 uAlbedo;
        uniform float uMetallic;
        uniform float uRoughness;
        uniform float uSpecularStrength;
        uniform vec3 uEmissive;
        uniform float uAlpha;
        uniform vec3 uKeyColor;
        uniform vec3 uFillColor;
        uniform vec3 uRimColor;
        uniform float uExposure;
        uniform float uAmbientBoost;
        uniform int uEnhanced;
        uniform int uQuality;
        uniform int uHasShadowMap;
        uniform sampler2D uShadowMap;
        out vec4 FragColor;

        float calculateShadow(float ndl) {
            if (uHasShadowMap == 0) return 0.0;
            vec3 projCoords = (vShadowPos.xyz / vShadowPos.w) * 0.5 + 0.5;
            if (projCoords.x < 0.0 || projCoords.x > 1.0 ||
                projCoords.y < 0.0 || projCoords.y > 1.0 ||
                projCoords.z > 1.0) return 0.0;
            float bias = max(0.006 * (1.0 - ndl), 0.0020);
            float cmpDepth = projCoords.z - bias;
            if (uQuality == 1) {
                return cmpDepth > texture(uShadowMap, projCoords.xy).r ? 1.0 : 0.0;
            }
            vec2 t = 0.75 / vec2(textureSize(uShadowMap, 0));
            float shadow = 0.0;
            shadow += cmpDepth > texture(uShadowMap, projCoords.xy + vec2(-t.x, -t.y)).r ? 0.25 : 0.0;
            shadow += cmpDepth > texture(uShadowMap, projCoords.xy + vec2( t.x, -t.y)).r ? 0.25 : 0.0;
            shadow += cmpDepth > texture(uShadowMap, projCoords.xy + vec2(-t.x,  t.y)).r ? 0.25 : 0.0;
            shadow += cmpDepth > texture(uShadowMap, projCoords.xy + vec2( t.x,  t.y)).r ? 0.25 : 0.0;
            return shadow;
        }

        vec3 envFromZ(float dz) {
            float up = clamp(dz * 0.5 + 0.5, 0.0, 1.0);
            vec3 sky = mix(vec3(0.42, 0.52, 0.62), vec3(0.13, 0.20, 0.32), smoothstep(0.45, 1.0, up));
            return mix(vec3(0.16, 0.13, 0.10), sky, smoothstep(0.25, 0.75, up));
        }

        float approxSSAO(vec3 n) {
            float normalVar = clamp(length(fwidth(n)), 0.0, 1.0);
            float depthVar = clamp(length(vec2(dFdx(gl_FragCoord.z), dFdy(gl_FragCoord.z))) * 220.0, 0.0, 1.0);
            float cavity = clamp(normalVar * 0.85 + depthVar * 0.55, 0.0, 1.0);
            return 1.0 - cavity * 0.38;
        }

        void main() {
            vec3 N = normalize(vNormal);
            vec3 L = normalize(uLightPos - vWorldPos);
            vec3 V = normalize(uCamPos - vWorldPos);
            vec3 H = normalize(L + V);
            float ndl = max(dot(N, L), 0.0);
            float ndv = max(dot(N, V), 0.0);
            float shininess = mix(128.0, 8.0, clamp(uRoughness, 0.0, 1.0));
            float specTerm = pow(max(dot(N, H), 0.0), shininess) * uSpecularStrength;
            vec3 F0 = mix(vec3(0.04), uAlbedo, uMetallic);
            vec3 specular = mix(vec3(specTerm), F0 * specTerm, uMetallic);
            float lit = 1.0 - calculateShadow(ndl);
            float hemi = clamp(N.z * 0.5 + 0.5, 0.0, 1.0);
            vec3 ambient = (0.22 + 0.12 * hemi) * uAmbientBoost * uAlbedo;
            vec3 diffuse = ndl * uAlbedo * uKeyColor * (1.0 - 0.22 * uMetallic) * lit;
            vec3 color = ambient + diffuse + specular * uKeyColor * lit + uEmissive;

            vec3 R = reflect(-V, N);
            vec3 env = envFromZ(R.z);
            float om = 1.0 - ndv;
            float f2 = om * om;
            float fresnelEnv = f2 * f2;
            color += env * mix(0.05, 0.42, uMetallic) * (0.35 + 0.65 * fresnelEnv) * (0.35 + 0.65 * lit);

            if (uQuality == 0) color *= approxSSAO(N);

            if (uEnhanced == 1) {
                vec3 L2 = normalize(vec3(-uLightPos.x * 0.85, -uLightPos.y * 0.85, max(240.0, uLightPos.z * 0.72)) - vWorldPos);
                vec3 H2 = normalize(L2 + V);
                float ndl2 = max(dot(N, L2), 0.0);
                float spec2 = pow(max(dot(N, H2), 0.0), max(12.0, shininess * 0.65)) * (uSpecularStrength * 0.62);
                float fresnel = fresnelEnv * om;
                float horizon = smoothstep(-0.2, 0.8, N.z);
                float smoothFactor = 1.0 - uRoughness;
                vec3 bounce = 0.09 * uAlbedo * uFillColor * (1.0 - horizon);
                vec3 skyBounce = envFromZ(N.z) * (0.14 + 0.18 * smoothFactor);
                vec3 groundBounce = envFromZ(-N.z) * (0.06 + 0.06 * horizon);
                vec3 gi = (skyBounce + groundBounce) * uAlbedo;
                vec3 rrMix = mix(env * mix(vec3(1.0), uAlbedo, 0.35), env, clamp(fresnel * 1.15, 0.0, 1.0));
                color = color
                      + 0.34 * ndl2 * uAlbedo * uFillColor * (0.45 + 0.55 * lit)
                      + spec2 * mix(vec3(0.55), F0, 0.7) * uFillColor * lit
                      + fresnel * uRimColor * (0.22 + 0.34 * uMetallic)
                      + bounce
                      + gi
                      + rrMix * (0.12 + 0.24 * smoothFactor)
                      + uEmissive * 0.65;
                // ACES Filmic tone mapping
                vec3 x = color * uExposure;
                color = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
            } else {
                color = clamp(color * uExposure, 0.0, 1.0);
            }
            FragColor = vec4(color, uAlpha);
        }
    )")) {
        qWarning() << "PCB3DView: main fragment shader failed:" << m_shader.log();
    }
    if (!m_shader.link()) qWarning() << "PCB3DView: main link failed:" << m_shader.log();
}

void PCB3DView::initPickShader() {
    m_pickShader.removeAllShaders();
    if (!m_pickShader.addShaderFromSourceCode(QOpenGLShader::Vertex, R"(
        #version 330 core
        layout(location = 0) in vec3 aPos;
        uniform mat4 uModel;
        uniform mat4 uView;
        uniform mat4 uProj;
        uniform float uExplodeOffset;
        void main() {
            vec4 wp = uModel * vec4(aPos, 1.0);
            wp.z += uExplodeOffset;
            gl_Position = uProj * uView * wp;
        }
    )")) {
        qWarning() << "PCB3DView: pick vertex shader failed:" << m_pickShader.log();
    }
    if (!m_pickShader.addShaderFromSourceCode(QOpenGLShader::Fragment, R"(
        #version 330 core
        uniform vec3 uIdColor;
        out vec4 FragColor;
        void main() {
            FragColor = vec4(uIdColor, 1.0);
        }
    )")) {
        qWarning() << "PCB3DView: pick fragment shader failed:" << m_pickShader.log();
    }
    if (!m_pickShader.link()) qWarning() << "PCB3DView: pick link failed:" << m_pickShader.log();
}

void PCB3DView::updateProjectionMatrix() {
    const float w = std::max(1, width());
    const float h = std::max(1, height());
    const float aspect = w / h;
    m_projection.setToIdentity();
    if (m_orthographic) {
        const float halfHeight = std::max(10.0f, std::abs(m_zoom) * 0.5f);
        const float halfWidth = halfHeight * aspect;
        m_projection.ortho(-halfWidth, halfWidth, -halfHeight, halfHeight, -4000.0f, 4000.0f);
    } else {
        m_projection.perspective(45.0f, aspect, 0.1f, 4000.0f);
    }
}

void PCB3DView::applyMaterial(MaterialKind material, float alpha, bool hovered) {
    QVector3D emissive(0.0f, 0.0f, 0.0f);
    switch (material) {
    case MaterialKind::SolderMask:
        m_shader.setUniformValue("uAlbedo", colorToVec3(m_soldermaskColor));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.80f);
        m_shader.setUniformValue("uSpecularStrength", 0.18f);
        break;
    case MaterialKind::Dielectric:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.86f, 0.80f, 0.62f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.92f);
        m_shader.setUniformValue("uSpecularStrength", 0.06f);
        break;
    case MaterialKind::CopperTop: {
        // Traces under green/colored soldermask read as slightly brighter raised metallic ridges
        const QVector3D maskCol = colorToVec3(m_soldermaskColor);
        const QVector3D covered(std::min(1.0f, maskCol.x() * 1.40f + 0.03f),
                                std::min(1.0f, maskCol.y() * 1.38f + 0.08f),
                                std::min(1.0f, maskCol.z() * 1.35f + 0.04f));
        m_shader.setUniformValue("uAlbedo", covered);
        m_shader.setUniformValue("uMetallic", 0.25f);
        m_shader.setUniformValue("uRoughness", 0.36f);
        m_shader.setUniformValue("uSpecularStrength", 0.58f);
        break;
    }
    case MaterialKind::CopperBottom: {
        const QVector3D maskCol = colorToVec3(m_soldermaskColor);
        const QVector3D covered(std::min(1.0f, maskCol.x() * 1.32f + 0.02f),
                                std::min(1.0f, maskCol.y() * 1.32f + 0.06f),
                                std::min(1.0f, maskCol.z() * 1.30f + 0.03f));
        m_shader.setUniformValue("uAlbedo", covered);
        m_shader.setUniformValue("uMetallic", 0.25f);
        m_shader.setUniformValue("uRoughness", 0.38f);
        m_shader.setUniformValue("uSpecularStrength", 0.52f);
        break;
    }
    case MaterialKind::CopperInner:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.92f, 0.58f, 0.22f));
        m_shader.setUniformValue("uMetallic", 0.95f);
        m_shader.setUniformValue("uRoughness", 0.22f);
        m_shader.setUniformValue("uSpecularStrength", 1.05f);
        break;
    case MaterialKind::Plating:
        switch (m_surfaceFinish) {
        case SurfaceFinish::HASLSilver:
            m_shader.setUniformValue("uAlbedo", QVector3D(0.84f, 0.86f, 0.89f));
            m_shader.setUniformValue("uMetallic", 0.94f);
            m_shader.setUniformValue("uRoughness", 0.22f);
            m_shader.setUniformValue("uSpecularStrength", 1.18f);
            break;
        case SurfaceFinish::OSPCopper:
            m_shader.setUniformValue("uAlbedo", QVector3D(0.90f, 0.53f, 0.31f));
            m_shader.setUniformValue("uMetallic", 0.95f);
            m_shader.setUniformValue("uRoughness", 0.24f);
            m_shader.setUniformValue("uSpecularStrength", 1.15f);
            break;
        case SurfaceFinish::ImmersionTin:
            m_shader.setUniformValue("uAlbedo", QVector3D(0.79f, 0.82f, 0.85f));
            m_shader.setUniformValue("uMetallic", 0.90f);
            m_shader.setUniformValue("uRoughness", 0.28f);
            m_shader.setUniformValue("uSpecularStrength", 1.02f);
            break;
        case SurfaceFinish::ENIGGold:
        default:
            m_shader.setUniformValue("uAlbedo", QVector3D(0.94f, 0.77f, 0.34f));
            m_shader.setUniformValue("uMetallic", 0.97f);
            m_shader.setUniformValue("uRoughness", 0.16f);
            m_shader.setUniformValue("uSpecularStrength", 1.28f);
            break;
        }
        break;
    case MaterialKind::DrillHole:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.045f, 0.055f, 0.070f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.96f);
        m_shader.setUniformValue("uSpecularStrength", 0.02f);
        break;
    case MaterialKind::Silkscreen:
        m_shader.setUniformValue("uAlbedo", colorToVec3(m_silkscreenColor));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.86f);
        m_shader.setUniformValue("uSpecularStrength", 0.05f);
        break;
    case MaterialKind::Plastic:
        m_shader.setUniformValue("uAlbedo", colorToVec3(m_componentColor));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.84f);
        m_shader.setUniformValue("uSpecularStrength", 0.16f);
        break;
    case MaterialKind::ComponentEpoxy:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.11f, 0.12f, 0.14f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.62f);
        m_shader.setUniformValue("uSpecularStrength", 0.26f);
        break;
    case MaterialKind::ComponentCeramic:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.72f, 0.49f, 0.28f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.44f);
        m_shader.setUniformValue("uSpecularStrength", 0.36f);
        break;
    case MaterialKind::ComponentResistor:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.14f, 0.16f, 0.19f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.48f);
        m_shader.setUniformValue("uSpecularStrength", 0.32f);
        break;
    case MaterialKind::ComponentFerrite:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.24f, 0.26f, 0.30f));
        m_shader.setUniformValue("uMetallic", 0.15f);
        m_shader.setUniformValue("uRoughness", 0.56f);
        m_shader.setUniformValue("uSpecularStrength", 0.36f);
        break;
    case MaterialKind::ComponentMetal:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.80f, 0.82f, 0.86f));
        m_shader.setUniformValue("uMetallic", 0.94f);
        m_shader.setUniformValue("uRoughness", 0.20f);
        m_shader.setUniformValue("uSpecularStrength", 1.20f);
        break;
    case MaterialKind::ComponentGold:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.90f, 0.72f, 0.28f));
        m_shader.setUniformValue("uMetallic", 0.96f);
        m_shader.setUniformValue("uRoughness", 0.18f);
        m_shader.setUniformValue("uSpecularStrength", 1.25f);
        break;
    case MaterialKind::ComponentLED:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.92f, 0.94f, 0.96f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.22f);
        m_shader.setUniformValue("uSpecularStrength", 0.75f);
        emissive = QVector3D(0.22f, 0.26f, 0.10f);
        break;
    case MaterialKind::Collision:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.92f, 0.22f, 0.22f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.55f);
        m_shader.setUniformValue("uSpecularStrength", 0.20f);
        emissive = QVector3D(0.08f, 0.01f, 0.01f);
        break;
    case MaterialKind::AxisX:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.95f, 0.25f, 0.25f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.5f);
        m_shader.setUniformValue("uSpecularStrength", 0.2f);
        break;
    case MaterialKind::AxisY:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.25f, 0.9f, 0.35f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.5f);
        m_shader.setUniformValue("uSpecularStrength", 0.2f);
        break;
    case MaterialKind::AxisZ:
        m_shader.setUniformValue("uAlbedo", QVector3D(0.3f, 0.55f, 0.95f));
        m_shader.setUniformValue("uMetallic", 0.0f);
        m_shader.setUniformValue("uRoughness", 0.5f);
        m_shader.setUniformValue("uSpecularStrength", 0.2f);
        break;
    }
    if (hovered) emissive += QVector3D(0.14f, 0.18f, 0.24f);
    m_shader.setUniformValue("uEmissive", emissive);
    m_shader.setUniformValue("uAlpha", alpha);
}

bool PCB3DView::batchVisible(const GpuBatch& b) const {
    switch (b.layer) {
    case LayerFlag::Substrate: return m_showSubstrate;
    case LayerFlag::Dielectric: return m_showSubstrate;
    case LayerFlag::CopperTop: return m_showCopperTop;
    case LayerFlag::CopperBottom: return m_showCopperBottom;
    case LayerFlag::CopperInner: return m_showCopperTop || m_showCopperBottom;
    case LayerFlag::Plating: return m_showCopperTop || m_showCopperBottom;
    case LayerFlag::Silkscreen: return m_showSilkscreen;
    case LayerFlag::Component: return m_showComponents;
    }
    return true;
}

void PCB3DView::rebuildSceneCache() {
    QElapsedTimer rt;
    rt.start();

    m_batches.clear();
    m_componentDraws.clear();
    m_pickProxies.clear();
    m_netSegs.clear();
    m_netPads.clear();
    m_componentRefs.clear();
    m_pickGrid = PickGrid();
    m_boardTri = TriMesh2D();
    m_boardOuterWall.clear();
    m_boardHoleWalls.clear();
    if (m_meshBakeCache.size() > 400) m_meshBakeCache.clear();

    if (!m_scene) {
        if (context() && context()->isValid() && m_staticVbo.isCreated() && m_staticVbo.bind()) {
            m_staticVbo.allocate(nullptr, 0);
            m_staticVbo.release();
        }
        if (context() && context()->isValid() && m_staticEbo.isCreated() && m_staticEbo.bind()) {
            m_staticEbo.allocate(nullptr, 0);
            m_staticEbo.release();
        }
        m_totalTriangles = 0;
        m_sceneDirty = false;
    m_shadowDirty = true;
        return;
    }

    QVector<Vertex> verts;      // final GPU build buffer
    QVector<Vertex> copperTopV;
    QVector<Vertex> copperBottomV;
    QVector<Vertex> copperIn1V;
    QVector<Vertex> copperIn2V;
    QVector<Vertex> platingV;
    QVector<Vertex> drillHoleV;
    QVector<Vertex> silkV;
    QVector<Vertex> silkBotV;
    copperTopV.reserve(65536);
    copperBottomV.reserve(32768);
    copperIn1V.reserve(32768);
    copperIn2V.reserve(32768);
    platingV.reserve(65536);
    drillHoleV.reserve(32768);
    silkV.reserve(65536);
    silkBotV.reserve(8192);
    QVector<Vertex> silkCompV;
    QVector<Vertex> silkCompBotV;

    bool hasContentBounds = false;
    float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
    auto includePoint = [&](float x, float y) {
        if (!hasContentBounds) {
            minX = maxX = x;
            minY = maxY = y;
            hasContentBounds = true;
            return;
        }
        minX = std::min(minX, x);
        minY = std::min(minY, y);
        maxX = std::max(maxX, x);
        maxY = std::max(maxY, y);
    };

    bool hasEdgeCuts = false;
    float ecMinX = 0.0f, ecMinY = 0.0f, ecMaxX = 0.0f, ecMaxY = 0.0f;
    QList<QPolygonF> edgeCutPolygons;
    QList<QPair<QPointF, QPointF>> edgeCutSegments;
    auto includeEdgePoint = [&](float x, float y) {
        if (!hasEdgeCuts) {
            ecMinX = ecMaxX = x;
            ecMinY = ecMaxY = y;
            hasEdgeCuts = true;
            return;
        }
        ecMinX = std::min(ecMinX, x);
        ecMinY = std::min(ecMinY, y);
        ecMaxX = std::max(ecMaxX, x);
        ecMaxY = std::max(ecMaxY, y);
    };

    // ---- Copper / pads / vias / silk images -------------------------------
    for (QGraphicsItem* item : m_scene->items()) {
        PCBItem* pcb = dynamic_cast<PCBItem*>(item);
        if (!pcb) continue;
        if (!passesSelectionFilter(pcb)) continue;

        if (pcb->layer() == PCBLayerManager::EdgeCuts) {
            if (TraceItem* trace = dynamic_cast<TraceItem*>(pcb)) {
                const QPointF startScene = trace->mapToScene(trace->startPoint());
                const QPointF endScene = trace->mapToScene(trace->endPoint());
                includeEdgePoint(float(startScene.x()), float(-startScene.y()));
                includeEdgePoint(float(endScene.x()), float(-endScene.y()));
                edgeCutSegments.append({startScene, endScene});
            } else if (CopperPourItem* pour = dynamic_cast<CopperPourItem*>(pcb)) {
                QPolygonF poly;
                const QPolygonF src = pour->polygon();
                for (const QPointF& point : src) {
                    const QPointF scenePoint = pour->mapToScene(point);
                    poly << scenePoint;
                    includeEdgePoint(float(scenePoint.x()), float(-scenePoint.y()));
                }
                if (poly.size() >= 3) edgeCutPolygons.append(ensureClosedPolygon(poly));
            }
            continue;
        }

        if (!m_netFilter.isEmpty() && pcb->netName() != m_netFilter) continue;

        float cz = kCopperZTop;
        if (pcb->layer() == PCBLayerManager::TopCopper) {
            cz = kCopperZTop;
        } else if (pcb->layer() == PCBLayerManager::BottomCopper) {
            cz = kCopperZBottom - kCopperThickness;
        } else if (pcb->layer() >= 100) {
            const int internalIdx = pcb->layer() - 100;
            const float factor = (internalIdx == 1) ? 0.34f : -0.34f;
            cz = (kBoardThickness * 0.5f) * factor;
        }
        const float faceZ = (pcb->layer() == PCBLayerManager::BottomCopper) ? cz : (cz + kCopperThickness);

        if (CopperPourItem* pour = dynamic_cast<CopperPourItem*>(pcb)) {
            const int lay = pcb->layer();
            const bool isTopCu = (lay == PCBLayerManager::TopCopper);
            const bool isBotCu = (lay == PCBLayerManager::BottomCopper);
            const bool isInnerCu = (lay >= 100);
            const bool isTopSilk = (lay == PCBLayerManager::TopSilkscreen);
            const bool isBotSilk = (lay == PCBLayerManager::BottomSilkscreen);
            if (!isTopCu && !isBotCu && !isInnerCu && !isTopSilk && !isBotSilk) continue;
            const QPolygonF src = pour->polygon();
            if (src.size() < 3) continue;
            QPolygonF scenePoly;
            scenePoly.reserve(src.size());
            for (const QPointF& pt : src) {
                const QPointF sp = pour->mapToScene(pt);
                scenePoly.append(sp);
                if (isTopCu || isBotCu || isInnerCu)
                    includePoint(float(sp.x()), float(-sp.y()));
            }
            const QPolygonF simp = simplifyCopperPolygon(scenePoly, (isTopSilk || isBotSilk) ? 0.05 : 0.12);
            if (simp.size() < 3) continue;
            const TriMesh2D tm = triangulatePolygonFast(simp);
            if (tm.idx.isEmpty()) continue;
            if (isTopCu) {
                emitTriMeshFace(copperTopV, tm, kCopperZTop + kCopperThickness * 0.58f, true);
            } else if (isBotCu) {
                emitTriMeshFace(copperBottomV, tm, kCopperZBottom - kCopperThickness * 0.58f, false);
            } else if (isInnerCu) {
                const int internalIdx = lay - 100;
                const float iz = (internalIdx == 1) ? ((kBoardThickness * 0.5f) * 0.34f)
                                                    : (-(kBoardThickness * 0.5f) * 0.34f);
                QVector<Vertex>& target = (internalIdx == 1) ? copperIn1V : copperIn2V;
                emitTriMeshFace(target, tm, iz, internalIdx == 1);
            } else if (isTopSilk) {
                emitTriMeshFace(silkV, tm, kCopperZTop + kCopperThickness + 0.019f, true);
            } else if (isBotSilk) {
                emitTriMeshFace(silkBotV, tm, kCopperZBottom - kCopperThickness - 0.019f, false);
            }
            continue;
        }

        if (TraceItem* trace = dynamic_cast<TraceItem*>(pcb)) {
            const int lay = pcb->layer();
            const bool isSilk = (lay == PCBLayerManager::TopSilkscreen ||
                                 lay == PCBLayerManager::BottomSilkscreen);
            const bool isCopper = (lay == PCBLayerManager::TopCopper ||
                                   lay == PCBLayerManager::BottomCopper ||
                                   lay >= 100);
            if (!isCopper && !isSilk) continue;
            QPointF s2 = trace->mapToScene(trace->startPoint());
            QPointF e2 = trace->mapToScene(trace->endPoint());
            QVector2D d(float(e2.x() - s2.x()), float(-(e2.y() - s2.y())));
            const float lenSq = d.lengthSquared();
            if (lenSq < 1e-9f) continue;
            if (isSilk) {
                const bool topSilk = (lay == PCBLayerManager::TopSilkscreen);
                const float silkZ = topSilk
                    ? (kCopperZTop + kCopperThickness + 0.018f)
                    : (kCopperZBottom - kCopperThickness - 0.018f);
                const float halfW = std::max(0.07f, float(trace->width()) * 0.5f);
                const float invLen = 1.0f / std::sqrt(lenSq);
                const QVector2D n(-d.y() * invLen * halfW, d.x() * invLen * halfW);
                const QVector3D a(float(s2.x()) + n.x(), float(-s2.y()) + n.y(), silkZ);
                const QVector3D b(float(e2.x()) + n.x(), float(-e2.y()) + n.y(), silkZ);
                const QVector3D c(float(e2.x()) - n.x(), float(-e2.y()) - n.y(), silkZ);
                const QVector3D e(float(s2.x()) - n.x(), float(-s2.y()) - n.y(), silkZ);
                if (topSilk) appendQuad(silkV, a, e, c, b, {0, 0, 1.0f});
                else appendQuad(silkBotV, a, b, c, e, {0, 0, -1.0f});
                continue;
            }
            includePoint(float(s2.x()), float(-s2.y()));
            includePoint(float(e2.x()), float(-e2.y()));
            if (faceZ > 0) appendCopperTrace(copperTopV, s2, e2, float(trace->width()), faceZ, kCopperZTop, true);
            else appendCopperTrace(copperBottomV, s2, e2, float(trace->width()), faceZ, kCopperZBottom, false);
            if (!pcb->netName().isEmpty()) {
                const float expF = (lay == PCBLayerManager::TopCopper) ? 0.46f
                                 : (lay == PCBLayerManager::BottomCopper) ? -0.46f
                                 : ((lay - 100) == 1 ? 0.22f : -0.22f);
                m_netSegs.push_back({QVector3D(float(s2.x()), float(-s2.y()), faceZ),
                                     QVector3D(float(e2.x()), float(-e2.y()), faceZ),
                                     expF, pcb->netName()});
            }
            continue;
        }

        if (PadItem* pad = dynamic_cast<PadItem*>(pcb)) {
            QRectF r = pad->boundingRect();
            const float drill = float(pad->drillSize());
            const float padZTop = kCopperZTop + kCopperThickness + 0.008f;
            const float padZBot = kCopperZBottom - kCopperThickness - 0.008f;
            if (drill > 0.01f) {
                const QPointF sc = pad->mapToScene(0, 0);
                const float px = float(sc.x());
                const float py = float(-sc.y());
                const float rIn = std::max(0.01f, drill * 0.5f);
                const float rOut = std::max(rIn + 0.015f, std::min(float(r.width()), float(r.height())) * 0.5f);
                includePoint(px - rOut, py - rOut);
                includePoint(px + rOut, py + rOut);
                const int segs = (rOut >= 1.5f) ? 24 : ((rOut >= 0.7f) ? 14 : 10);
                appendRing(platingV, px, py, rIn, rOut, padZTop, true, segs);
                appendRing(platingV, px, py, rIn, rOut, padZBot, false, segs);
                appendCylinder(platingV, px, py, rIn + 0.008f, padZTop, padZBot, segs);
                appendDisk(drillHoleV, px, py, rIn, padZTop - 0.002f, true, segs);
                appendDisk(drillHoleV, px, py, rIn, padZBot + 0.002f, false, segs);
            } else {
                const float padZ = (faceZ > 0) ? padZTop : padZBot;
                QPointF c1 = pad->mapToScene(r.topLeft());
                QPointF c2 = pad->mapToScene(r.topRight());
                QPointF c3 = pad->mapToScene(r.bottomRight());
                QPointF c4 = pad->mapToScene(r.bottomLeft());
                QVector3D a(float(c1.x()), float(-c1.y()), padZ);
                QVector3D b(float(c2.x()), float(-c2.y()), padZ);
                QVector3D c(float(c3.x()), float(-c3.y()), padZ);
                QVector3D d(float(c4.x()), float(-c4.y()), padZ);
                includePoint(a.x(), a.y());
                includePoint(c.x(), c.y());
                if (faceZ > 0) appendQuad(platingV, a, d, c, b, {0, 0, 1.0f});
                else appendQuad(platingV, a, b, c, d, {0, 0, -1.0f});
            }
            continue;
        }

        if (ViaItem* via = dynamic_cast<ViaItem*>(pcb)) {
            const QPointF sp = via->scenePos();
            const float px = float(sp.x());
            const float py = float(-sp.y());
            const float outer = std::max(0.02f, float(via->diameter()) * 0.5f);
            const float drill = std::max(0.01f, float(via->drillSize()) * 0.5f);
            const float viaZTop = kCopperZTop + kCopperThickness + 0.006f;
            const float viaZBot = kCopperZBottom - kCopperThickness - 0.006f;
            const int vSegs = (outer >= 0.6f) ? 14 : 10;
            appendRing(platingV, px, py, drill, outer, viaZTop, true, vSegs);
            appendRing(platingV, px, py, drill, outer, viaZBot, false, vSegs);
            appendCylinder(platingV, px, py, drill + 0.008f, viaZTop, viaZBot, vSegs);
            appendDisk(drillHoleV, px, py, drill, viaZTop - 0.002f, true, vSegs);
            appendDisk(drillHoleV, px, py, drill, viaZBot + 0.002f, false, vSegs);
            includePoint(px - outer, py - outer);
            includePoint(px + outer, py + outer);
            continue;
        }

        if (PCBImageItem* image = dynamic_cast<PCBImageItem*>(pcb)) {
            const QImage& stencil = image->fabPreview();
            if (stencil.isNull()) continue;
            const QRectF localRect = image->boundingRect();
            const float silkZ = (pcb->layer() == PCBLayerManager::BottomCopper)
                ? (kCopperZBottom - kCopperThickness - 0.01f)
                : (kCopperZTop + kCopperThickness + 0.01f);
            const QVector3D silkNormal = (pcb->layer() == PCBLayerManager::BottomCopper)
                ? QVector3D(0, 0, -1) : QVector3D(0, 0, 1);
            const int w = stencil.width();
            const int h = stencil.height();
            if (w <= 0 || h <= 0) continue;
            for (int y = 0; y < h; ++y) {
                int x = 0;
                while (x < w) {
                    while (x < w && QColor::fromRgba(stencil.pixel(x, y)).alpha() < 10) ++x;
                    if (x >= w) break;
                    const int runStart = x;
                    while (x < w && QColor::fromRgba(stencil.pixel(x, y)).alpha() >= 10) ++x;
                    const int runEnd = x;
                    const qreal x0 = localRect.left() + (qreal(runStart) / qreal(w)) * localRect.width();
                    const qreal x1 = localRect.left() + (qreal(runEnd) / qreal(w)) * localRect.width();
                    const qreal y0 = localRect.top() + (qreal(y) / qreal(h)) * localRect.height();
                    const qreal y1 = localRect.top() + (qreal(y + 1) / qreal(h)) * localRect.height();
                    const QPointF tl = image->mapToScene(QPointF(x0, y0));
                    const QPointF tr = image->mapToScene(QPointF(x1, y0));
                    const QPointF br = image->mapToScene(QPointF(x1, y1));
                    const QPointF bl = image->mapToScene(QPointF(x0, y1));
                    appendMappedQuad(silkV, tl, tr, br, bl, silkZ, silkNormal);
                    includePoint(float(tl.x()), float(-tl.y()));
                    includePoint(float(br.x()), float(-br.y()));
                }
            }
            continue;
        }
    }

    const QList<QPolygonF> traceEdgeCutPolygons = buildClosedPolygonsFromSegments(edgeCutSegments);
    for (const QPolygonF& poly : traceEdgeCutPolygons)
        edgeCutPolygons.append(ensureClosedPolygon(poly));

    // ---- Components (shared baked meshes + material-merged world batches) -
    QMap<int, QVector<Vertex>> mergedCompTopVerts;
    QMap<int, QVector<Vertex>> mergedCompBotVerts;
    float compZmin = 1e9f, compZmax = -1e9f;
    for (QGraphicsItem* item : m_scene->items()) {
        ComponentItem* comp = dynamic_cast<ComponentItem*>(item);
        if (!comp) continue;
        if (!passesSelectionFilter(comp)) continue;

        const QSizeF compSz = comp->size();
        const QRectF r = (compSz.isValid() && compSz.width() > 0.0 && compSz.height() > 0.0)
            ? QRectF(-compSz.width() * 0.5, -compSz.height() * 0.5, compSz.width(), compSz.height())
            : comp->boundingRect();
        const float hx = float(r.width() * 0.5);
        const float hy = float(r.height() * 0.5);
        const float hz = float((comp->height() > 0.0) ? comp->height() : 2.0);
        const QPointF cp = comp->scenePos();
        const bool isBottom = (comp->layer() == PCBLayerManager::BottomCopper);
        const float compZ = isBottom ? (kCopperZBottom - kCopperThickness - 0.02f)
                                     : (kCopperZTop + kCopperThickness + 0.02f);

        m_componentRefs.insert(comp->id(), comp->name());
        const QString typeUpper = comp->componentType().toUpper();
        const QString nameUpper = comp->name().toUpper();
        const bool isLed = typeUpper.contains("LED") || nameUpper.startsWith("D");
        const bool isMetal = typeUpper.contains("CONN") || typeUpper.contains("USB") ||
                             typeUpper.contains("SHIELD") || typeUpper.contains("SMA") ||
                             typeUpper.contains("ANT") || typeUpper.contains("COAX") ||
                             typeUpper.contains("BAT");
        const MaterialKind compMat = isLed ? MaterialKind::ComponentLED
                                           : (isMetal ? MaterialKind::ComponentMetal : MaterialKind::Plastic);

        auto makePlacement = [&](const QVector3D& off, const QVector3D& rot) {
            QMatrix4x4 m;
            m.translate(float(cp.x()), float(-cp.y()), compZ);
            // Mapping 2D (x, y) -> 3D (x, -y) negates Z-axis rotation angle.
            m.rotate(float(-comp->rotation()), 0, 0, 1);
            if (isBottom) m.rotate(180.0f, 0, 1, 0);
            m.translate(off.x(), -off.y(), off.z());
            m.rotate(rot.z(), 0, 0, 1);
            m.rotate(rot.y(), 0, 1, 0);
            m.rotate(rot.x(), 1, 0, 0);
            return m;
        };

        struct LocalPart {
            QString key;
            QMatrix4x4 placement;
            float alpha = 1.0f;
            MaterialKind material = MaterialKind::Plastic;
            bool hasInlineBake = false;
            MeshBake inlineBake;
        };
        QVector<LocalPart> parts;

        if (m_renderMode == RenderMode::Full) {
            if (!comp->modelPath().isEmpty()) {
                const QVector3D vs = comp->modelScale3D();
                const QVector3D scale(float(comp->modelScale()) * vs.x(),
                                      float(comp->modelScale()) * vs.y(),
                                      float(comp->modelScale()) * vs.z());
                const QVector3D mrot = comp->modelRotation();
                const QString key = QStringLiteral("p|%1|%2|%3|%4|%5|%6|%7")
                    .arg(comp->modelPath())
                    .arg(scale.x(), 0, 'g', 5).arg(scale.y(), 0, 'g', 5).arg(scale.z(), 0, 'g', 5)
                    .arg(mrot.x(), 0, 'g', 5).arg(mrot.y(), 0, 'g', 5).arg(mrot.z(), 0, 'g', 5);
                const MeshBake& baked = bakeMesh(key, comp->modelPath(), scale, mrot);
                if (!baked.vertices.isEmpty()) {
                    LocalPart p;
                    p.key = key;
                    p.placement = makePlacement(comp->modelOffset(), mrot);
                    p.alpha = 1.0f;
                    p.material = compMat;
                    parts.push_back(p);
                }
            }
            if (parts.isEmpty() && FootprintLibraryManager::instance().hasFootprint(comp->componentType())) {
                const FootprintDefinition def = FootprintLibraryManager::instance().findFootprint(comp->componentType());
                QList<Footprint3DModel> models = def.models3D();
                if (models.isEmpty() && !def.model3D().filename.trimmed().isEmpty())
                    models.append(def.model3D());
                int mi = 0;
                for (const Footprint3DModel& m3 : models) {
                    ++mi;
                    if (!m3.visible || m3.filename.trimmed().isEmpty()) continue;
                    const QString key = QStringLiteral("f|%1|%2|%3|%4|%5|%6|%7|%8")
                        .arg(m3.filename).arg(mi)
                        .arg(m3.scale.x(), 0, 'g', 5).arg(m3.scale.y(), 0, 'g', 5).arg(m3.scale.z(), 0, 'g', 5)
                        .arg(m3.rotation.x(), 0, 'g', 5).arg(m3.rotation.y(), 0, 'g', 5).arg(m3.rotation.z(), 0, 'g', 5);
                    const MeshBake& baked = bakeMesh(key, m3.filename, m3.scale, m3.rotation);
                    if (!baked.vertices.isEmpty()) {
                        LocalPart p;
                        p.key = key;
                        p.placement = makePlacement(m3.offset, m3.rotation);
                        p.alpha = m3.opacity;
                        p.material = compMat;
                        parts.push_back(p);
                    }
                }
            }
        }

        if (parts.isEmpty()) {
            // Collect child pads in component-local 3D coordinates (accounting for bottom-layer Y-flip)
            QVector<PadItem*> childPads;
            bool hasThroughHole = false;
            for (QGraphicsItem* ch : comp->childItems()) {
                if (auto* pad = dynamic_cast<PadItem*>(ch)) {
                    childPads.push_back(pad);
                    if (pad->drillSize() > 0.05) hasThroughHole = true;
                }
            }

            // Extract alpha prefix of reference designator (e.g. "R58" -> "R", "TP3" -> "TP")
            QString refPrefix;
            for (const QChar& c : nameUpper) {
                if (c.isLetter()) refPrefix.append(c);
                else break;
            }

            // Suppress placeholder 3D bodies on non-physical footprints (fiducials, test points, mounting holes, logos)
            const bool isNonPhysical =
                refPrefix == "TP" || refPrefix == "FID" || refPrefix == "H" || refPrefix == "MH" ||
                refPrefix == "SYM" || refPrefix == "REF" || refPrefix == "LOGO" || refPrefix == "G" ||
                typeUpper.contains("FIDUCIAL") || typeUpper.contains("TESTPOINT") ||
                typeUpper.contains("MOUNTINGHOLE") || typeUpper.contains("LOGO") ||
                typeUpper.contains("SYMBOL") ||
                (childPads.size() <= 1 && (hx < 0.25f && hy < 0.25f));

            if (!isNonPhysical && hx > 0.08f && hy > 0.08f) {
                const QMatrix4x4 basePlacement = makePlacement(QVector3D(0, 0, 0), QVector3D(0, 0, 0));
                auto emitProcedural = [&](MaterialKind mat, QVector<Vertex>&& v, float alpha = 1.0f) {
                    if (v.isEmpty()) return;
                    LocalPart p;
                    p.placement = basePlacement;
                    p.alpha = alpha;
                    p.material = mat;
                    p.hasInlineBake = true;
                    QVector3D bmin(1e9f, 1e9f, 1e9f), bmax(-1e9f, -1e9f, -1e9f);
                    for (const Vertex& vx : v) {
                        bmin.setX(std::min(bmin.x(), vx.pos.x()));
                        bmin.setY(std::min(bmin.y(), vx.pos.y()));
                        bmin.setZ(std::min(bmin.z(), vx.pos.z()));
                        bmax.setX(std::max(bmax.x(), vx.pos.x()));
                        bmax.setY(std::max(bmax.y(), vx.pos.y()));
                        bmax.setZ(std::max(bmax.z(), vx.pos.z()));
                    }
                    p.inlineBake.vertices = std::move(v);
                    p.inlineBake.bmin = bmin;
                    p.inlineBake.bmax = bmax;
                    parts.push_back(std::move(p));
                };

                const float major = std::max(hx, hy);
                const float minor = std::min(hx, hy);
                const bool xMajor = (hx >= hy);

                const bool isHeader = (refPrefix == "J" || refPrefix == "JP" || refPrefix == "P" ||
                                       refPrefix == "CN" || refPrefix == "CON" ||
                                       typeUpper.contains("PINHEADER") || typeUpper.contains("PINSOCKET") ||
                                       typeUpper.contains("CONNECTOR"));
                const bool isResistor = (refPrefix == "R" || refPrefix == "RN" || typeUpper.contains("RESISTOR"));
                const bool isCap = (refPrefix == "C" || typeUpper.contains("CAPACITOR"));
                const bool isInductor = (refPrefix == "L" || refPrefix == "FB" || typeUpper.contains("INDUCTOR"));
                const bool isDiodeOrLed = (refPrefix == "D" || refPrefix == "LED" || typeUpper.contains("LED") || typeUpper.contains("DIODE"));
                const bool isLedPkg = (typeUpper.contains("LED") || nameUpper.startsWith("LED"));
                const bool isSwitch = (refPrefix == "SW" || refPrefix == "S" || typeUpper.contains("SWITCH"));
                const bool isPot = (refPrefix == "RV" || refPrefix == "VR" || typeUpper.contains("POTENTIOMETER"));
                const bool isIC = (refPrefix == "U" || refPrefix == "Q" || refPrefix == "IC" ||
                                   typeUpper.contains("SO-") || typeUpper.contains("QFN") ||
                                   typeUpper.contains("QFP") || typeUpper.contains("SOT") ||
                                   typeUpper.contains("LFPAK") || typeUpper.contains("DFN") ||
                                   childPads.size() >= 4);

                if (isHeader && (hasThroughHole || childPads.size() >= 2)) {
                    // Pin header / socket / horizontal right-angle header / terminal block
                    const bool isHoriz = typeUpper.contains("HORIZONTAL");
                    const bool isSocket = typeUpper.contains("SOCKET");
                    const bool isTerminalBlock = typeUpper.contains("PHOENIX") || typeUpper.contains("TERMINAL");
                    const float pinHalf = 0.32f;
                    QVector<Vertex> bodyV, goldV, metalV;
                    if (isHoriz && !isTerminalBlock && !isSocket) {
                        // Right-angle horizontal pin header (e.g. PinHeader_2x07_P2.54mm_Horizontal):
                        // plastic insulator shroud on +X side + L-shaped gold pins extending horizontally in +X
                        const float shroudX0 = hx - 0.15f;
                        const float shroudX1 = hx + 2.45f;
                        const float pinTipX = hx + 8.60f;
                        const bool dualRow = (hx >= 1.5f);
                        const float shroudH = dualRow ? 5.08f : 2.54f;
                        appendBoxAt(bodyV, shroudX0, shroudX1, -hy, hy, 0.0f, shroudH);
                        for (PadItem* pad : childPads) {
                            const QPointF lp = pad->pos();
                            const float px = isBottom ? float(-lp.x()) : float(lp.x());
                            const float py = float(-lp.y());
                            const float zBend = (dualRow && px < 0.0f) ? 3.81f : 1.27f;
                            // Vertical leg from pad up to bend height
                            appendBoxAt(goldV, px - pinHalf, px + pinHalf, py - pinHalf, py + pinHalf, 0.0f, zBend + pinHalf);
                            // Horizontal pin extending in +X through the shroud and past the board edge
                            appendBoxAt(goldV, px - pinHalf, pinTipX, py - pinHalf, py + pinHalf, zBend - pinHalf, zBend + pinHalf);
                        }
                    } else if (isTerminalBlock) {
                        // Pluggable/screw terminal block: stepped housing + slotted screws + wire-entry cages
                        const float bodyH = 6.8f;
                        const float stepH = bodyH * 0.76f;
                        appendBoxAt(bodyV, -hx, hx, -hy, hy, 0.0f, stepH);
                        appendBoxAt(bodyV, -hx * 0.94f, hx * 0.94f, -hy * 0.92f, hy * 0.92f, stepH, bodyH);
                        for (PadItem* pad : childPads) {
                            const QPointF lp = pad->pos();
                            const float px = isBottom ? float(-lp.x()) : float(lp.x());
                            const float py = float(-lp.y());
                            // Recessed metallic screw head + dark cross-slot on top
                            appendCappedCylinder(metalV, px, py, 0.85f, bodyH - 0.05f, bodyH + 0.18f, 14);
                            appendBoxAt(bodyV, px - 0.62f, px + 0.62f, py - 0.12f, py + 0.12f, bodyH + 0.14f, bodyH + 0.24f);
                            appendBoxAt(bodyV, px - 0.12f, px + 0.12f, py - 0.62f, py + 0.62f, bodyH + 0.14f, bodyH + 0.24f);
                            // Brass wire-entry cage visible on outward face
                            if (xMajor) {
                                appendBoxAt(goldV, px - 0.65f, px + 0.65f, -hy - 0.06f, -hy + 0.25f, 1.3f, 3.6f);
                            } else {
                                appendBoxAt(goldV, -hx - 0.06f, -hx + 0.25f, py - 0.65f, py + 0.65f, 1.3f, 3.6f);
                            }
                        }
                    } else {
                        // Vertical pin header or pin socket
                        const float bodyH = isSocket ? 6.2f : 2.5f;
                        const float pinTop = isSocket ? 6.6f : 7.8f;
                        appendBoxAt(bodyV, -hx, hx, -hy, hy, 0.0f, bodyH);
                        for (PadItem* pad : childPads) {
                            const QPointF lp = pad->pos();
                            const float px = isBottom ? float(-lp.x()) : float(lp.x());
                            const float py = float(-lp.y());
                            appendBoxAt(goldV, px - pinHalf, px + pinHalf, py - pinHalf, py + pinHalf, 0.0f, pinTop);
                        }
                    }
                    emitProcedural(MaterialKind::ComponentEpoxy, std::move(bodyV));
                    emitProcedural(MaterialKind::ComponentGold, std::move(goldV));
                    emitProcedural(MaterialKind::ComponentMetal, std::move(metalV));
                } else if (isResistor && !hasThroughHole) {
                    // SMD chip resistor: dark charcoal body + silver end-cap terminations
                    const float h = std::clamp(minor * 0.85f, 0.45f, 0.95f);
                    const float capLen = std::clamp(major * 0.28f, 0.25f, 1.1f);
                    QVector<Vertex> bodyV, metalV;
                    if (xMajor) {
                        appendBoxAt(bodyV, -hx + capLen * 0.7f, hx - capLen * 0.7f, -hy * 0.92f, hy * 0.92f, 0.02f, h);
                        appendBoxAt(metalV, -hx, -hx + capLen, -hy, hy, 0.0f, h * 1.04f);
                        appendBoxAt(metalV, hx - capLen, hx, -hy, hy, 0.0f, h * 1.04f);
                    } else {
                        appendBoxAt(bodyV, -hx * 0.92f, hx * 0.92f, -hy + capLen * 0.7f, hy - capLen * 0.7f, 0.02f, h);
                        appendBoxAt(metalV, -hx, hx, -hy, -hy + capLen, 0.0f, h * 1.04f);
                        appendBoxAt(metalV, -hx, hx, hy - capLen, hy, 0.0f, h * 1.04f);
                    }
                    emitProcedural(MaterialKind::ComponentResistor, std::move(bodyV));
                    emitProcedural(MaterialKind::ComponentMetal, std::move(metalV));
                } else if (isCap) {
                    const bool isCylCan = (hasThroughHole && minor >= 1.8f) || (minor >= 3.2f && major / std::max(0.1f, minor) < 1.35f);
                    const bool isTantalum = !isCylCan && !hasThroughHole &&
                                            (typeUpper.contains("TANTALUM") || typeUpper.contains("CP_") ||
                                             (major >= 2.6f && minor >= 1.2f));
                    if (isCylCan) {
                        // Cylindrical electrolytic / radial capacitor can with top polarity stripe
                        const float rad = std::min(hx, hy) * 0.92f;
                        const float h = std::clamp(rad * 1.9f, 4.5f, 9.0f);
                        QVector<Vertex> baseV, canV;
                        appendBoxAt(baseV, -rad, rad, -rad, rad, 0.0f, 0.55f);
                        appendCappedCylinder(canV, 0.0f, 0.0f, rad * 0.96f, 0.55f, h, 20);
                        appendBoxAt(baseV, -rad * 0.85f, -rad * 0.35f, -rad * 0.65f, rad * 0.65f, h, h + 0.08f);
                        emitProcedural(MaterialKind::ComponentEpoxy, std::move(baseV));
                        emitProcedural(MaterialKind::ComponentMetal, std::move(canV));
                    } else if (isTantalum) {
                        // Molded SMD tantalum capacitor: beveled tan-amber body + anode polarity bar + J-leads
                        const float h = std::clamp(minor * 0.95f, 1.3f, 2.6f);
                        const float leadW = std::clamp(minor * 0.55f, 0.6f, 1.4f);
                        const float leadLen = std::clamp(major * 0.16f, 0.4f, 1.0f);
                        QVector<Vertex> bodyV, metalV, barV;
                        appendBoxAt(bodyV, -hx * 0.86f, hx * 0.86f, -hy * 0.88f, hy * 0.88f, 0.12f, h * 0.82f);
                        appendBoxAt(bodyV, -hx * 0.78f, hx * 0.78f, -hy * 0.80f, hy * 0.80f, h * 0.82f, h);
                        if (xMajor) {
                            appendBoxAt(barV, -hx * 0.76f, -hx * 0.48f, -hy * 0.78f, hy * 0.78f, h, h + 0.09f);
                            appendBoxAt(metalV, -hx, -hx + leadLen, -leadW * 0.5f, leadW * 0.5f, 0.0f, h * 0.48f);
                            appendBoxAt(metalV, hx - leadLen, hx, -leadW * 0.5f, leadW * 0.5f, 0.0f, h * 0.48f);
                        } else {
                            appendBoxAt(barV, -hx * 0.78f, hx * 0.78f, -hy * 0.76f, -hy * 0.48f, h, h + 0.09f);
                            appendBoxAt(metalV, -leadW * 0.5f, leadW * 0.5f, -hy, -hy + leadLen, 0.0f, h * 0.48f);
                            appendBoxAt(metalV, -leadW * 0.5f, leadW * 0.5f, hy - leadLen, hy, 0.0f, h * 0.48f);
                        }
                        emitProcedural(MaterialKind::ComponentCeramic, std::move(bodyV));
                        emitProcedural(MaterialKind::ComponentMetal, std::move(metalV));
                        emitProcedural(MaterialKind::ComponentEpoxy, std::move(barV));
                    } else {
                        // SMD MLCC: warm ceramic tan body + bright silver end-caps
                        const float h = std::clamp(minor * 1.05f, 0.55f, 1.8f);
                        const float capLen = std::clamp(major * 0.26f, 0.25f, 1.0f);
                        QVector<Vertex> bodyV, metalV;
                        if (xMajor) {
                            appendBoxAt(bodyV, -hx + capLen * 0.65f, hx - capLen * 0.65f, -hy * 0.94f, hy * 0.94f, 0.02f, h);
                            appendBoxAt(metalV, -hx, -hx + capLen, -hy, hy, 0.0f, h * 1.04f);
                            appendBoxAt(metalV, hx - capLen, hx, -hy, hy, 0.0f, h * 1.04f);
                        } else {
                            appendBoxAt(bodyV, -hx * 0.94f, hx * 0.94f, -hy + capLen * 0.65f, hy - capLen * 0.65f, 0.02f, h);
                            appendBoxAt(metalV, -hx, hx, -hy, -hy + capLen, 0.0f, h * 1.04f);
                            appendBoxAt(metalV, -hx, hx, hy - capLen, hy, 0.0f, h * 1.04f);
                        }
                        emitProcedural(MaterialKind::ComponentCeramic, std::move(bodyV));
                        emitProcedural(MaterialKind::ComponentMetal, std::move(metalV));
                    }
                } else if (isInductor) {
                    // Shielded power inductor: dark ferrite block + metallic side terminals
                    const float h = std::clamp(minor * 0.95f, 1.8f, 4.5f);
                    QVector<Vertex> coreV, metalV;
                    appendBoxAt(coreV, -hx * 0.92f, hx * 0.92f, -hy * 0.92f, hy * 0.92f, 0.15f, h);
                    appendCappedCylinder(coreV, 0.0f, 0.0f, minor * 0.72f, h, h + 0.35f, 20);
                    const float tLen = std::clamp(major * 0.18f, 0.4f, 1.2f);
                    if (xMajor) {
                        appendBoxAt(metalV, -hx, -hx + tLen, -hy * 0.7f, hy * 0.7f, 0.0f, h * 0.45f);
                        appendBoxAt(metalV, hx - tLen, hx, -hy * 0.7f, hy * 0.7f, 0.0f, h * 0.45f);
                    } else {
                        appendBoxAt(metalV, -hx * 0.7f, hx * 0.7f, -hy, -hy + tLen, 0.0f, h * 0.45f);
                        appendBoxAt(metalV, -hx * 0.7f, hx * 0.7f, hy - tLen, hy, 0.0f, h * 0.45f);
                    }
                    emitProcedural(MaterialKind::ComponentFerrite, std::move(coreV));
                    emitProcedural(MaterialKind::ComponentMetal, std::move(metalV));
                } else if (isDiodeOrLed) {
                    const float h = std::clamp(minor * 0.85f, 0.55f, 1.2f);
                    const float capLen = std::clamp(major * 0.24f, 0.25f, 0.9f);
                    QVector<Vertex> bodyV, metalV, accentV;
                    if (isLedPkg) {
                        // SMD LED: white ceramic base + stepped translucent dome lens + glowing die core
                        appendBoxAt(bodyV, -hx * 0.86f, hx * 0.86f, -hy * 0.88f, hy * 0.88f, 0.0f, h * 0.52f);
                        appendBoxAt(accentV, -hx * 0.58f, hx * 0.58f, -hy * 0.66f, hy * 0.66f, h * 0.52f, h * 0.98f);
                        appendCappedCylinder(accentV, 0.0f, 0.0f, std::min(hx, hy) * 0.44f, h * 0.96f, h * 1.38f, 12);
                    } else {
                        // SMD diode: dark epoxy body + white cathode band
                        appendBoxAt(bodyV, -hx * 0.82f, hx * 0.82f, -hy * 0.88f, hy * 0.88f, 0.05f, h);
                        if (xMajor)
                            appendBoxAt(accentV, -hx * 0.72f, -hx * 0.48f, -hy * 0.89f, hy * 0.89f, h, h + 0.06f);
                        else
                            appendBoxAt(accentV, -hx * 0.89f, hx * 0.89f, -hy * 0.72f, -hy * 0.48f, h, h + 0.06f);
                    }
                    if (xMajor) {
                        appendBoxAt(metalV, -hx, -hx + capLen, -hy * 0.85f, hy * 0.85f, 0.0f, h * 0.65f);
                        appendBoxAt(metalV, hx - capLen, hx, -hy * 0.85f, hy * 0.85f, 0.0f, h * 0.65f);
                    } else {
                        appendBoxAt(metalV, -hx * 0.85f, hx * 0.85f, -hy, -hy + capLen, 0.0f, h * 0.65f);
                        appendBoxAt(metalV, -hx * 0.85f, hx * 0.85f, hy - capLen, hy, 0.0f, h * 0.65f);
                    }
                    emitProcedural(isLedPkg ? MaterialKind::Silkscreen : MaterialKind::ComponentEpoxy, std::move(bodyV));
                    emitProcedural(MaterialKind::ComponentMetal, std::move(metalV));
                    emitProcedural(isLedPkg ? MaterialKind::ComponentLED : MaterialKind::Silkscreen, std::move(accentV));
                } else if (isSwitch) {
                    // Slide/tactile switch: metallic shell + black actuator nub
                    const float h = 2.8f;
                    QVector<Vertex> metalV, nubV;
                    appendBoxAt(metalV, -hx * 0.92f, hx * 0.92f, -hy * 0.92f, hy * 0.92f, 0.0f, h);
                    const float nubR = std::clamp(minor * 0.45f, 0.6f, 1.4f);
                    appendBoxAt(nubV, -nubR, nubR, -nubR * 0.7f, nubR * 0.7f, h, h + 1.8f);
                    emitProcedural(MaterialKind::ComponentMetal, std::move(metalV));
                    emitProcedural(MaterialKind::ComponentEpoxy, std::move(nubV));
                } else if (isPot) {
                    // Potentiometer: dark body + cylindrical metallic shaft
                    const float bodyH = 4.5f;
                    const float shaftR = std::clamp(minor * 0.42f, 1.5f, 3.0f);
                    QVector<Vertex> bodyV, shaftV;
                    appendBoxAt(bodyV, -hx * 0.9f, hx * 0.9f, -hy * 0.9f, hy * 0.9f, 0.0f, bodyH);
                    appendCappedCylinder(shaftV, 0.0f, 0.0f, shaftR, bodyH, bodyH + 4.5f, 20);
                    emitProcedural(MaterialKind::ComponentEpoxy, std::move(bodyV));
                    emitProcedural(MaterialKind::ComponentMetal, std::move(shaftV));
                } else if (isIC) {
                    // IC / MOSFET: matte dark epoxy body inset inside pad ring + metallic leads + Pin-1 dot
                    const float h = std::clamp(minor * 0.35f, 0.95f, 1.85f);
                    const float insetX = (hx > 1.8f) ? std::min(0.85f, hx * 0.24f) : hx * 0.14f;
                    const float insetY = (hy > 1.8f) ? std::min(0.85f, hy * 0.24f) : hy * 0.14f;
                    const float bx = std::max(0.35f, hx - insetX);
                    const float by = std::max(0.35f, hy - insetY);
                    QVector<Vertex> bodyV, leadV, markV;
                    appendBoxAt(bodyV, -bx, bx, -by, by, 0.12f, h);
                    for (PadItem* pad : childPads) {
                        const QPointF lp = pad->pos();
                        const float px = isBottom ? float(-lp.x()) : float(lp.x());
                        const float py = float(-lp.y());
                        const QSizeF ps = pad->size();
                        const float pw = std::clamp(float(ps.width()) * 0.36f, 0.12f, 0.55f);
                        const float ph = std::clamp(float(ps.height()) * 0.36f, 0.12f, 0.55f);
                        // Foot on pad + knee rising into epoxy body
                        appendBoxAt(leadV, px - pw, px + pw, py - ph, py + ph, 0.0f, h * 0.42f);
                        // Bridge toward body center if pad sits outside body
                        const float cx = std::clamp(px, -bx, bx);
                        const float cy = std::clamp(py, -by, by);
                        if (std::abs(px - cx) > 0.05f || std::abs(py - cy) > 0.05f) {
                            appendBoxAt(leadV,
                                        std::min(px, cx) - pw * 0.6f, std::max(px, cx) + pw * 0.6f,
                                        std::min(py, cy) - ph * 0.6f, std::max(py, cy) + ph * 0.6f,
                                        h * 0.22f, h * 0.45f);
                        }
                    }
                    // Pin-1 orientation dot near corner of top surface
                    const float dotR = std::clamp(std::min(bx, by) * 0.18f, 0.18f, 0.55f);
                    appendCappedCylinder(markV, -bx + dotR * 2.0f, by - dotR * 2.0f, dotR, h, h + 0.05f, 12);
                    emitProcedural(MaterialKind::ComponentEpoxy, std::move(bodyV));
                    emitProcedural(MaterialKind::ComponentMetal, std::move(leadV));
                    emitProcedural(MaterialKind::Silkscreen, std::move(markV));
                } else {
                    // Generic realistic component fallback
                    const float h = std::clamp((comp->height() > 0.0) ? float(comp->height()) : (minor * 0.65f), 0.7f, 2.2f);
                    QVector<Vertex> bodyV;
                    appendBoxAt(bodyV, -hx, hx, -hy, hy, 0.0f, h);
                    emitProcedural(compMat, std::move(bodyV));
                }
            }
        }

        QVector3D wbmin(1e9f, 1e9f, 1e9f), wbmax(-1e9f, -1e9f, -1e9f);
        for (const LocalPart& p : parts) {
            const MeshBake* bakePtr = nullptr;
            if (p.hasInlineBake) {
                if (!p.inlineBake.vertices.isEmpty()) bakePtr = &p.inlineBake;
            } else {
                auto pit = m_meshBakeCache.constFind(p.key);
                if (pit != m_meshBakeCache.constEnd() && !pit.value().vertices.isEmpty())
                    bakePtr = &pit.value();
            }
            if (!bakePtr) continue;
            const MeshBake& bake = *bakePtr;

            const float alpha = std::clamp(p.alpha, 0.05f, 1.0f);
            ComponentDraw cd;
            cd.id = comp->id();
            cd.material = p.material;
            cd.alpha = alpha;
            cd.placement = p.placement;
            transformAabb(p.placement, bake.bmin, bake.bmax, cd.wbmin, cd.wbmax);

            if (alpha >= 0.99f) {
                // Pre-transform into world space and merge by MaterialKind (top/bottom split for live shader explode)
                QVector<Vertex>& bucket = isBottom ? mergedCompBotVerts[int(p.material)]
                                                   : mergedCompTopVerts[int(p.material)];
                bucket.reserve(bucket.size() + bake.vertices.size());
                const QMatrix3x3 nMat = p.placement.normalMatrix();
                for (const Vertex& lv : bake.vertices) {
                    const QVector3D wp = p.placement.map(lv.pos);
                    const float nx = nMat(0, 0) * lv.nrm.x() + nMat(0, 1) * lv.nrm.y() + nMat(0, 2) * lv.nrm.z();
                    const float ny = nMat(1, 0) * lv.nrm.x() + nMat(1, 1) * lv.nrm.y() + nMat(1, 2) * lv.nrm.z();
                    const float nz = nMat(2, 0) * lv.nrm.x() + nMat(2, 1) * lv.nrm.y() + nMat(2, 2) * lv.nrm.z();
                    bucket.push_back({wp, QVector3D(nx, ny, nz).normalized()});
                }
                cd.batchIndex = -1;
                m_componentDraws.push_back(cd);
            } else {
                cd.batchIndex = int(m_batches.size());
                GpuBatch b;
                b.first = int(verts.size());
                b.count = int(bake.vertices.size());
                b.layer = LayerFlag::Component;
                b.material = p.material;
                b.castShadow = true;
                b.explodeFactor = isBottom ? -1.0f : 1.0f;
                b.componentIndex = int(m_componentDraws.size());
                verts.append(bake.vertices);
                b.bmin = cd.wbmin;
                b.bmax = cd.wbmax;
                m_batches.push_back(b);
                m_componentDraws.push_back(cd);
            }

            wbmin.setX(std::min(wbmin.x(), cd.wbmin.x()));
            wbmin.setY(std::min(wbmin.y(), cd.wbmin.y()));
            wbmin.setZ(std::min(wbmin.z(), cd.wbmin.z()));
            wbmax.setX(std::max(wbmax.x(), cd.wbmax.x()));
            wbmax.setY(std::max(wbmax.y(), cd.wbmax.y()));
            wbmax.setZ(std::max(wbmax.z(), cd.wbmax.z()));
        }
        if (wbmin.x() < 1e8f) {
            QString primaryNet;
            for (QGraphicsItem* child : comp->childItems()) {
                if (auto* pad = dynamic_cast<PadItem*>(child)) {
                    const QString pn = pad->netName();
                    if (!pn.isEmpty()) {
                        const QPointF sp = pad->scenePos();
                        const float pz = isBottom ? (kCopperZBottom - kCopperThickness - 0.006f)
                                                  : (kCopperZTop + kCopperThickness + 0.006f);
                        m_netPads.push_back({QVector3D(float(sp.x()), float(-sp.y()), pz),
                                             std::max(0.35f, float(std::max(pad->size().width(), pad->size().height()) * 0.5)),
                                             0.0f, pn});
                        if (primaryNet.isEmpty() || (primaryNet.compare("GND", Qt::CaseInsensitive) == 0 &&
                                                     pn.compare("GND", Qt::CaseInsensitive) != 0)) {
                            primaryNet = pn;
                        }
                    }
                }
            }
            m_pickProxies.push_back({comp->id(), wbmin, wbmax, isBottom ? -1.0f : 1.0f,
                                     comp->componentType(), primaryNet});
            compZmin = std::min(compZmin, wbmin.z());
            compZmax = std::max(compZmax, wbmax.z());
            includePoint(wbmin.x(), wbmin.y());
            includePoint(wbmax.x(), wbmax.y());
        }

        // High-resolution silkscreen from footprint graphics child items
        const float silkZ = isBottom ? (kCopperZBottom - kCopperThickness - 0.01f)
                                     : (kCopperZTop + kCopperThickness + 0.01f);
        const QVector3D silkNormal = isBottom ? QVector3D(0, 0, -1) : QVector3D(0, 0, 1);
        for (QGraphicsItem* child : comp->childItems()) {
            if (!child || !child->isVisible()) continue;
            auto addLine = [&](const QPointF& la, const QPointF& lb, float lw) {
                const QPointF a2 = comp->mapToScene(child->mapToParent(la));
                const QPointF b2 = comp->mapToScene(child->mapToParent(lb));
                appendThickSegment(silkCompV, a2, b2, lw, silkZ, silkNormal);
                includePoint(float(a2.x()), float(-a2.y()));
                includePoint(float(b2.x()), float(-b2.y()));
            };
            if (auto* li = dynamic_cast<QGraphicsLineItem*>(child)) {
                const QLineF ln = li->line();
                addLine(ln.p1(), ln.p2(), std::max(0.08f, float(li->pen().widthF())));
                continue;
            }
            if (auto* ri = dynamic_cast<QGraphicsRectItem*>(child)) {
                const QRectF rr = ri->rect();
                const float lw = std::max(0.08f, float(ri->pen().widthF()));
                addLine(rr.topLeft(), rr.topRight(), lw);
                addLine(rr.topRight(), rr.bottomRight(), lw);
                addLine(rr.bottomRight(), rr.bottomLeft(), lw);
                addLine(rr.bottomLeft(), rr.topLeft(), lw);
                continue;
            }
            if (auto* ei = dynamic_cast<QGraphicsEllipseItem*>(child)) {
                const QRectF rr = ei->rect();
                const float lw = std::max(0.08f, float(ei->pen().widthF()));
                const int seg = 72;
                QPointF prev(rr.center().x() + rr.width() * 0.5, rr.center().y());
                for (int s = 1; s <= seg; ++s) {
                    const float a = float(2.0 * M_PI * s / seg);
                    const QPointF cur(rr.center().x() + std::cos(a) * rr.width() * 0.5,
                                      rr.center().y() + std::sin(a) * rr.height() * 0.5);
                    addLine(prev, cur, lw);
                    prev = cur;
                }
                continue;
            }
            if (auto* pi = dynamic_cast<QGraphicsPathItem*>(child)) {
                const QList<QPolygonF> polys = pi->path().toSubpathPolygons();
                const float lw = std::max(0.08f, float(pi->pen().widthF()));
                for (const QPolygonF& poly : polys) {
                    if (poly.size() < 2) continue;
                    for (int i = 1; i < poly.size(); ++i) addLine(poly[i - 1], poly[i], lw);
                }
                continue;
            }
            if (auto* gi = dynamic_cast<QGraphicsPolygonItem*>(child)) {
                const QPolygonF poly = gi->polygon();
                if (poly.size() < 2) continue;
                const float lw = std::max(0.08f, float(gi->pen().widthF()));
                for (int i = 1; i < poly.size(); ++i) addLine(poly[i - 1], poly[i], lw);
                addLine(poly.back(), poly.front(), lw);
                continue;
            }
        }
    }

    // ---- Board outline / stackup -------------------------------------------
    if (hasEdgeCuts) {
        minX = ecMinX; maxX = ecMaxX;
        minY = ecMinY; maxY = ecMaxY;
    } else if (hasContentBounds && minX < maxX && minY < maxY) {
        // Bounds already computed via includePoint()
    } else {
        QRectF br = m_scene->itemsBoundingRect();
        if (br.isEmpty()) br = QRectF(-50, -50, 100, 100);
        minX = float(br.left());
        maxX = float(br.right());
        minY = float(-br.bottom());
        maxY = float(-br.top());
    }
    if (minX >= maxX) { minX = -50.0f; maxX = 50.0f; }
    if (minY >= maxY) { minY = -50.0f; maxY = 50.0f; }
    const float margin = 1.0f;
    const float x1 = minX - margin;
    const float y1 = minY - margin;
    const float x2 = maxX + margin;
    const float y2 = maxY + margin;
    const float z = kBoardThickness * 0.5f;

    QPolygonF outerEdgeCutOutline;
    QList<QPolygonF> innerEdgeCutCutouts;
    qreal outerEdgeCutArea = 0.0;
    for (const QPolygonF& poly : edgeCutPolygons) {
        const qreal area = std::abs(polygonSignedArea(poly));
        if (area > outerEdgeCutArea) {
            if (!outerEdgeCutOutline.isEmpty()) innerEdgeCutCutouts.append(outerEdgeCutOutline);
            outerEdgeCutOutline = poly;
            outerEdgeCutArea = area;
        } else {
            innerEdgeCutCutouts.append(poly);
        }
    }
    const bool hasPolygonOutline = outerEdgeCutOutline.size() >= 4;

    auto flushLayer = [&](QVector<Vertex>& src, LayerFlag layer, MaterialKind mat, bool shadow, float expFactor = 0.0f) {
        if (src.isEmpty()) return;
        GpuBatch b;
        b.first = int(verts.size());
        b.count = int(src.size());
        b.explodeFactor = expFactor;
        b.layer = layer;
        b.material = mat;
        b.castShadow = shadow;
        verts.append(src);
        m_batches.push_back(b);
        computeBatchAabb(verts, m_batches.last().first, m_batches.last().count,
                         m_batches.last().bmin, m_batches.last().bmax);
    };

    // Vector stroke silkscreen text (board gr_text & visible footprint refdes on F.SilkS / B.SilkS)
    for (QGraphicsItem* item : m_scene->items()) {
        auto* txt = dynamic_cast<QGraphicsTextItem*>(item);
        if (!txt || txt->parentItem()) continue;
        const QVariant layVar = txt->data(0x534C4B4C);
        if (!layVar.isValid()) continue;
        const int lay = layVar.toInt();
        if (lay != PCBLayerManager::TopSilkscreen && lay != PCBLayerManager::BottomSilkscreen) continue;
        const QPointF sp = txt->scenePos();
        const float tx = float(sp.x());
        const float ty = float(-sp.y());
        if (hasEdgeCuts) {
            if (tx < ecMinX - 1.0f || tx > ecMaxX + 1.0f || ty < ecMinY - 1.0f || ty > ecMaxY + 1.0f) continue;
        }
        const bool topSilk = (lay == PCBLayerManager::TopSilkscreen);
        const float silkZ = topSilk
            ? (kCopperZTop + kCopperThickness + 0.020f)
            : (kCopperZBottom - kCopperThickness - 0.020f);
        const float charH = txt->data(0x534C4B48).isValid()
            ? float(txt->data(0x534C4B48).toDouble())
            : 0.9f;
        const int justify = txt->data(0x534C4B4A).isValid() ? txt->data(0x534C4B4A).toInt() : 0;
        appendSilkStrokeText(topSilk ? silkV : silkBotV, txt->toPlainText(), tx, ty, float(-txt->rotation()), charH, silkZ, topSilk, justify);
    }

    for (auto it = mergedCompTopVerts.begin(); it != mergedCompTopVerts.end(); ++it) {
        flushLayer(it.value(), LayerFlag::Component, static_cast<MaterialKind>(it.key()), true, 1.0f);
    }
    for (auto it = mergedCompBotVerts.begin(); it != mergedCompBotVerts.end(); ++it) {
        flushLayer(it.value(), LayerFlag::Component, static_cast<MaterialKind>(it.key()), true, -1.0f);
    }
    flushLayer(copperTopV, LayerFlag::CopperTop, MaterialKind::CopperTop, false, 0.46f);
    flushLayer(copperBottomV, LayerFlag::CopperBottom, MaterialKind::CopperBottom, false, -0.46f);
    flushLayer(platingV, LayerFlag::Plating, MaterialKind::Plating, false, 0.0f);
    flushLayer(drillHoleV, LayerFlag::Plating, MaterialKind::DrillHole, false, 0.0f);

    // Substrate
    {
        GpuBatch b;
        b.first = int(verts.size());
        b.layer = LayerFlag::Substrate;
        b.material = MaterialKind::SolderMask;
        b.castShadow = false;
        if (hasPolygonOutline) {
            QPolygonF openPoly = outerEdgeCutOutline;
            if (openPoly.first() == openPoly.last()) openPoly.removeLast();
            m_boardTri = triangulateBoard(openPoly, innerEdgeCutCutouts);
            m_boardOuterWall = openPoly;
            m_boardOuterWall << openPoly.first();
            emitTriMeshFace(verts, m_boardTri, z, true);
            emitTriMeshFace(verts, m_boardTri, -z, false);
            appendPolygonWalls(verts, m_boardOuterWall, z, -z);
            for (QPolygonF cutout : innerEdgeCutCutouts) {
                if (cutout.first() == cutout.last()) cutout.removeLast();
                if (cutout.size() < 3) continue;
                if (polygonSignedArea(cutout) > 0.0) std::reverse(cutout.begin(), cutout.end());
                QPolygonF closed = cutout;
                closed << cutout.first();
                m_boardHoleWalls.append(closed);
                appendPolygonWalls(verts, closed, z, -z);
            }
        } else {
            appendQuad(verts, {x1, y1, z}, {x2, y1, z}, {x2, y2, z}, {x1, y2, z}, {0, 0, 1});
            appendQuad(verts, {x1, y2, -z}, {x2, y2, -z}, {x2, y1, -z}, {x1, y1, -z}, {0, 0, -1});
            appendQuad(verts, {x1, y1, -z}, {x2, y1, -z}, {x2, y1, z}, {x1, y1, z}, {0, 1, 0});
            appendQuad(verts, {x2, y1, -z}, {x2, y2, -z}, {x2, y2, z}, {x2, y1, z}, {1, 0, 0});
            appendQuad(verts, {x2, y2, -z}, {x1, y2, -z}, {x1, y2, z}, {x2, y2, z}, {0, -1, 0});
            appendQuad(verts, {x1, y2, -z}, {x1, y1, -z}, {x1, y1, z}, {x1, y2, z}, {-1, 0, 0});
        }
        b.count = int(verts.size()) - b.first;
        m_batches.push_back(b);
        computeBatchAabb(verts, m_batches.last().first, m_batches.last().count,
                         m_batches.last().bmin, m_batches.last().bmax);
    }

    // Dielectric slabs
    {
        GpuBatch b;
        b.first = int(verts.size());
        b.layer = LayerFlag::Dielectric;
        b.material = MaterialKind::Dielectric;
        b.castShadow = false;
        const float innerZ1 = z * 0.34f;
        const float innerZ2 = -z * 0.34f;
        const float slabTops[3] = {z * 0.78f, innerZ1 - kCopperThickness * 0.4f, innerZ2 - kCopperThickness * 0.4f};
        const float slabBots[3] = {innerZ1 + kCopperThickness * 0.4f, innerZ2 + kCopperThickness * 0.4f, -z * 0.78f};
        for (int s = 0; s < 3; ++s) {
            const float za = slabTops[s];
            const float zb = slabBots[s];
            if (za <= zb + 1e-6f) continue;
            if (hasPolygonOutline) {
                emitTriMeshFace(verts, m_boardTri, za, true);
                emitTriMeshFace(verts, m_boardTri, zb, false);
                appendPolygonWalls(verts, m_boardOuterWall, za, zb);
                for (const QPolygonF& closed : m_boardHoleWalls)
                    appendPolygonWalls(verts, closed, za, zb);
            } else {
                appendQuad(verts, {x1, y1, za}, {x2, y1, za}, {x2, y2, za}, {x1, y2, za}, {0, 0, 1});
                appendQuad(verts, {x1, y2, zb}, {x2, y2, zb}, {x2, y1, zb}, {x1, y1, zb}, {0, 0, -1});
                appendQuad(verts, {x1, y1, zb}, {x2, y1, zb}, {x2, y1, za}, {x1, y1, za}, {0, 1, 0});
                appendQuad(verts, {x2, y1, zb}, {x2, y2, zb}, {x2, y2, za}, {x2, y1, za}, {1, 0, 0});
                appendQuad(verts, {x2, y2, zb}, {x1, y2, zb}, {x1, y2, za}, {x2, y2, za}, {0, -1, 0});
                appendQuad(verts, {x1, y2, zb}, {x1, y1, zb}, {x1, y1, za}, {x1, y2, za}, {-1, 0, 0});
            }
        }
        b.count = int(verts.size()) - b.first;
        if (b.count > 0) {
            m_batches.push_back(b);
            computeBatchAabb(verts, m_batches.last().first, m_batches.last().count,
                             m_batches.last().bmin, m_batches.last().bmax);
        }
    }

    // Internal copper planes (use real imported In1.Cu/In2.Cu pours when present, else solid fallback on >2-layer boards)
    if (!copperIn1V.isEmpty() || !copperIn2V.isEmpty()) {
        flushLayer(copperIn1V, LayerFlag::CopperInner, MaterialKind::CopperInner, false, 0.22f);
        flushLayer(copperIn2V, LayerFlag::CopperInner, MaterialKind::CopperInner, false, -0.22f);
    } else if (PCBLayerManager::instance().copperLayerCount() > 2) {
        const float innerZ1 = z * 0.34f;
        const float innerZ2 = -z * 0.34f;
        QVector<Vertex> fb1, fb2;
        if (hasPolygonOutline) {
            emitTriMeshFace(fb1, m_boardTri, innerZ1, true);
            emitTriMeshFace(fb2, m_boardTri, innerZ2, false);
        } else {
            appendQuad(fb1, {x1, y1, innerZ1}, {x2, y1, innerZ1}, {x2, y2, innerZ1}, {x1, y2, innerZ1}, {0, 0, 1});
            appendQuad(fb2, {x1, y2, innerZ2}, {x2, y2, innerZ2}, {x2, y1, innerZ2}, {x1, y1, innerZ2}, {0, 0, -1});
        }
        flushLayer(fb1, LayerFlag::CopperInner, MaterialKind::CopperInner, false, 0.22f);
        flushLayer(fb2, LayerFlag::CopperInner, MaterialKind::CopperInner, false, -0.22f);
    }

    // Silkscreen (images + component graphics)
    silkV.append(silkCompV);
    flushLayer(silkV, LayerFlag::Silkscreen, MaterialKind::Silkscreen, false, 0.56f);
    flushLayer(silkBotV, LayerFlag::Silkscreen, MaterialKind::Silkscreen, false, -0.56f);

    // Draw order: board first, components last (stable within groups)
    auto layerPriority = [](LayerFlag l) {
        switch (l) {
        case LayerFlag::Substrate: return 0;
        case LayerFlag::Dielectric: return 1;
        case LayerFlag::CopperInner: return 2;
        case LayerFlag::CopperTop: return 3;
        case LayerFlag::CopperBottom: return 4;
        case LayerFlag::Plating: return 5;
        case LayerFlag::Silkscreen: return 6;
        case LayerFlag::Component: return 7;
        }
        return 8;
    };
    std::stable_sort(m_batches.begin(), m_batches.end(),
                     [&](const GpuBatch& a, const GpuBatch& b) {
                         return layerPriority(a.layer) < layerPriority(b.layer);
                     });

    // Deduplicate vertices per batch into an indexed VBO + EBO (glDrawElements)
    QVector<Vertex> indexedVerts;
    QVector<uint32_t> indices;
    indexedVerts.reserve(verts.size() / 2);
    indices.reserve(verts.size());
    struct VKey {
        int32_t px, py, pz;
        int16_t nx, ny, nz;
        bool operator==(const VKey& o) const {
            return px == o.px && py == o.py && pz == o.pz &&
                   nx == o.nx && ny == o.ny && nz == o.nz;
        }
    };
    struct VKeyHash {
        size_t operator()(const VKey& k) const noexcept {
            uint64_t h = uint64_t(uint32_t(k.px)) * 73856093ULL ^
                         uint64_t(uint32_t(k.py)) * 19349663ULL ^
                         uint64_t(uint32_t(k.pz)) * 83492791ULL;
            h ^= (uint64_t(uint16_t(k.nx)) << 32) ^ (uint64_t(uint16_t(k.ny)) << 16) ^ uint64_t(uint16_t(k.nz));
            return size_t(h ^ (h >> 33));
        }
    };
    std::unordered_map<VKey, uint32_t, VKeyHash> vmap;
    for (GpuBatch& b : m_batches) {
        b.indexFirst = int(indices.size());
        b.indexCount = b.count;
        if (b.count <= 0) continue;
        vmap.clear();
        vmap.reserve(size_t(b.count) / 2 + 16);
        const int endIdx = b.first + b.count;
        for (int i = b.first; i < endIdx; ++i) {
            const Vertex& v = verts[i];
            const VKey key{
                int32_t(std::lround(v.pos.x() * 2000.0f)),
                int32_t(std::lround(v.pos.y() * 2000.0f)),
                int32_t(std::lround(v.pos.z() * 2000.0f)),
                int16_t(std::lround(v.nrm.x() * 512.0f)),
                int16_t(std::lround(v.nrm.y() * 512.0f)),
                int16_t(std::lround(v.nrm.z() * 512.0f)),
            };
            auto it = vmap.find(key);
            if (it != vmap.end()) {
                indices.push_back(it->second);
            } else {
                const uint32_t newIdx = uint32_t(indexedVerts.size());
                indexedVerts.push_back(v);
                vmap.emplace(key, newIdx);
                indices.push_back(newIdx);
            }
        }
    }
    m_uniqueVertices = int(indexedVerts.size());

    // Single indexed VBO + EBO upload per rebuild
    if (context() && context()->isValid() && m_staticVbo.isCreated() && m_staticVbo.bind()) {
        if (indexedVerts.isEmpty()) m_staticVbo.allocate(nullptr, 0);
        else m_staticVbo.allocate(indexedVerts.constData(), int(indexedVerts.size() * sizeof(Vertex)));
        m_staticVbo.release();
    }
    if (context() && context()->isValid() && m_staticEbo.isCreated() && m_staticEbo.bind()) {
        if (indices.isEmpty()) m_staticEbo.allocate(nullptr, 0);
        else m_staticEbo.allocate(indices.constData(), int(indices.size() * sizeof(uint32_t)));
        m_staticEbo.release();
    }

    m_totalTriangles = int(indices.size()) / 3;

    if (hasEdgeCuts && ecMaxX > ecMinX && ecMaxY > ecMinY) {
        m_boundsMin = QVector3D(ecMinX, ecMinY, -z);
        m_boundsMax = QVector3D(ecMaxX, ecMaxY, z);
    } else {
        m_boundsMin = QVector3D(minX, minY, -z);
        m_boundsMax = QVector3D(maxX, maxY, z);
    }
    if (compZmin < 1e8f) {
        m_boundsMin.setZ(std::min(m_boundsMin.z(), compZmin));
        m_boundsMax.setZ(std::max(m_boundsMax.z(), compZmax));
    }

    // Prune stale collision marks
    if (!m_collidedComponents.isEmpty()) {
        QSet<QUuid> live;
        for (const PickProxy& p : m_pickProxies) live.insert(p.id);
        QSet<QUuid> pruned;
        for (const QUuid& id : m_collidedComponents)
            if (live.contains(id)) pruned.insert(id);
        m_collidedComponents = pruned;
    }

    rebuildPickGrid();

    m_sceneDirty = false;
    m_rebuildMs = float(rt.elapsed());
    Q_EMIT statusUpdated(QStringLiteral("3D scene rebuilt in %1 ms · %2 triangles")
                             .arg(m_rebuildMs, 0, 'f', 1)
                             .arg(m_totalTriangles));
}

int PCB3DView::detectComponentCollisions() {
    if (m_sceneDirty) rebuildSceneCache();
    m_collidedComponents.clear();
    const int n = m_pickProxies.size();
    if (n < 2) {
        update();
        return 0;
    }
    // Sweep-and-prune along X
    QVector<int> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [this](int a, int b) {
        return m_pickProxies[a].bmin.x() < m_pickProxies[b].bmin.x();
    });
    constexpr float eps = 0.02f;
    int pairs = 0;
    for (int i = 0; i < n; ++i) {
        const PickProxy& A = m_pickProxies[order[i]];
        for (int j = i + 1; j < n; ++j) {
            const PickProxy& B = m_pickProxies[order[j]];
            if (B.bmin.x() > A.bmax.x() + eps) break;
            if (A.bmax.y() < B.bmin.y() + eps || B.bmax.y() < A.bmin.y() + eps) continue;
            if (A.bmax.z() < B.bmin.z() + eps || B.bmax.z() < A.bmin.z() + eps) continue;
            m_collidedComponents.insert(A.id);
            m_collidedComponents.insert(B.id);
            ++pairs;
        }
    }
    update();
    return pairs;
}

const PCB3DView::MeshBake& PCB3DView::bakeMesh(const QString& key, const QString& path,
                                               const QVector3D& scale, const QVector3D& rotDeg) {
    auto it = m_meshBakeCache.constFind(key);
    if (it != m_meshBakeCache.constEnd()) return it.value();

    MeshBake bake;
    bake.bmin = QVector3D(0, 0, 0);
    bake.bmax = QVector3D(0, 0, 0);
    const ObjMesh mesh = loadOBJ(path);
    Q_UNUSED(rotDeg)
    if (!mesh.vertices.isEmpty()) {
        const float sx = std::max(1e-4f, scale.x());
        const float sy = std::max(1e-4f, scale.y());
        const float sz = std::max(1e-4f, scale.z());
        bake.vertices.reserve(mesh.vertices.size());
        bake.bmin = QVector3D(1e9f, 1e9f, 1e9f);
        bake.bmax = QVector3D(-1e9f, -1e9f, -1e9f);
        for (const Vertex& v : mesh.vertices) {
            if (!isFinite3(v.pos)) continue;
            Vertex t;
            t.pos = QVector3D(v.pos.x() * sx, v.pos.y() * sy, v.pos.z() * sz);
            // Rotation is applied uniformly to pos & nrm via uModel in makePlacement()
            QVector3D nrm(v.nrm.x() / sx, v.nrm.y() / sy, v.nrm.z() / sz);
            if (nrm.lengthSquared() < 1e-12f) nrm = QVector3D(0, 0, 1);
            t.nrm = nrm.normalized();
            bake.vertices.push_back(t);
            bake.bmin.setX(std::min(bake.bmin.x(), t.pos.x()));
            bake.bmin.setY(std::min(bake.bmin.y(), t.pos.y()));
            bake.bmin.setZ(std::min(bake.bmin.z(), t.pos.z()));
            bake.bmax.setX(std::max(bake.bmax.x(), t.pos.x()));
            bake.bmax.setY(std::max(bake.bmax.y(), t.pos.y()));
            bake.bmax.setZ(std::max(bake.bmax.z(), t.pos.z()));
        }
    }
    it = m_meshBakeCache.insert(key, bake);
    return it.value();
}

void PCB3DView::setFrustumCullingEnabled(bool enabled) {
    m_enableFrustumCulling = enabled;
    update();
}

void PCB3DView::setHoverInfoEnabled(bool enabled) {
    m_showHoverInfo = enabled;
    update();
}

void PCB3DView::computeBatchAabb(const QVector<Vertex>& verts,
                                 int first, int count,
                                 QVector3D& bmin, QVector3D& bmax) {
    bmin = QVector3D(1e9f, 1e9f, 1e9f);
    bmax = QVector3D(-1e9f, -1e9f, -1e9f);
    if (count <= 0 || first < 0 || first + count > verts.size()) {
        bmin = QVector3D(0.0f, 0.0f, 0.0f);
        bmax = QVector3D(0.0f, 0.0f, 0.0f);
        return;
    }
    for (int i = first; i < first + count; ++i) {
        const QVector3D& p = verts[i].pos;
        bmin.setX(std::min(bmin.x(), p.x()));
        bmin.setY(std::min(bmin.y(), p.y()));
        bmin.setZ(std::min(bmin.z(), p.z()));
        bmax.setX(std::max(bmax.x(), p.x()));
        bmax.setY(std::max(bmax.y(), p.y()));
        bmax.setZ(std::max(bmax.z(), p.z()));
    }
}

PCB3DView::Frustum PCB3DView::extractFrustum(const QMatrix4x4& vp) const {
    Frustum f;
    auto row = [&](int r) { return QVector4D(vp(r, 0), vp(r, 1), vp(r, 2), vp(r, 3)); };
    const QVector4D r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    auto setPlane = [&](int index, const QVector4D& plane) {
        f.n[index] = QVector3D(plane.x(), plane.y(), plane.z());
        f.d[index] = plane.w();
        const float len = f.n[index].length();
        if (len > 1e-8f) { f.n[index] /= len; f.d[index] /= len; }
    };
    setPlane(0, r3 + r0); setPlane(1, r3 - r0);
    setPlane(2, r3 + r1); setPlane(3, r3 - r1);
    setPlane(4, r3 + r2); setPlane(5, r3 - r2);
    return f;
}

void PCB3DView::rebuildPickGrid() {
    m_pickGrid = PickGrid();
    const int n = int(m_pickProxies.size());
    if (n == 0) return;
    QVector3D bmin(1e9f, 1e9f, 1e9f), bmax(-1e9f, -1e9f, -1e9f);
    for (const PickProxy& p : m_pickProxies) {
        bmin.setX(std::min(bmin.x(), p.bmin.x()));
        bmin.setY(std::min(bmin.y(), p.bmin.y()));
        bmin.setZ(std::min(bmin.z(), p.bmin.z()));
        bmax.setX(std::max(bmax.x(), p.bmax.x()));
        bmax.setY(std::max(bmax.y(), p.bmax.y()));
        bmax.setZ(std::max(bmax.z(), p.bmax.z()));
    }
    const float dx = std::max(1.0f, bmax.x() - bmin.x());
    const float dy = std::max(1.0f, bmax.y() - bmin.y());
    float cell = std::sqrt(std::max(1.0f, (dx * dy) / float(n)));
    cell = std::clamp(cell, 10.0f, 80.0f);
    const int nx = std::max(1, int(std::ceil(dx / cell)));
    const int ny = std::max(1, int(std::ceil(dy / cell)));
    m_pickGrid.valid = true;
    m_pickGrid.bmin = bmin;
    m_pickGrid.bmax = bmax;
    m_pickGrid.cell = cell;
    m_pickGrid.nx = nx;
    m_pickGrid.ny = ny;
    m_pickGrid.cells.resize(nx * ny);
    auto clampX = [&](int v) { return std::clamp(v, 0, nx - 1); };
    auto clampY = [&](int v) { return std::clamp(v, 0, ny - 1); };
    for (int i = 0; i < n; ++i) {
        const PickProxy& p = m_pickProxies[i];
        int x0 = clampX(int(std::floor((p.bmin.x() - bmin.x()) / cell)));
        int x1 = clampX(int(std::floor((p.bmax.x() - bmin.x()) / cell)));
        int y0 = clampY(int(std::floor((p.bmin.y() - bmin.y()) / cell)));
        int y1 = clampY(int(std::floor((p.bmax.y() - bmin.y()) / cell)));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                m_pickGrid.cells[y * nx + x].push_back(i);
    }
}

bool PCB3DView::cpuPickGridAt(const QPoint& pos, QUuid& outId) const {
    if (!m_pickGrid.valid || m_pickProxies.isEmpty()) return false;
    const QVector3D ro = unprojectToWorld(pos, -1.0f);
    const QVector3D rf = unprojectToWorld(pos, 1.0f);
    const QVector3D rd = (rf - ro).normalized();
    auto rayInterval = [&](const QVector3D& boxMin, const QVector3D& boxMax,
                           float& tmin, float& tmax) -> bool {
        tmin = 0.0f; tmax = 1e30f;
        for (int axis = 0; axis < 3; ++axis) {
            const float origin = ro[axis], dir = rd[axis];
            if (std::abs(dir) < 1e-9f) {
                if (origin < boxMin[axis] || origin > boxMax[axis]) return false;
                continue;
            }
            float t1 = (boxMin[axis] - origin) / dir;
            float t2 = (boxMax[axis] - origin) / dir;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
        return true;
    };
    float t0 = 0.0f, t1 = 0.0f;
    if (!rayInterval(m_pickGrid.bmin, m_pickGrid.bmax, t0, t1) || t1 < 0.0f) return false;
    t0 = std::max(0.0f, t0);
    const float step = std::max(m_pickGrid.cell * 0.5f, 0.5f);
    const int steps = std::clamp(int((t1 - t0) / step), 8, 96);
    QVector<char> tested(int(m_pickProxies.size()), 0);
    float bestT = 1e30f;
    QUuid bestId;
    bool hit = false;
    for (int s = 0; s <= steps; ++s) {
        const float t = t0 + (t1 - t0) * (float(s) / float(steps));
        const QVector3D p = ro + rd * t;
        const int cx = int(std::floor((p.x() - m_pickGrid.bmin.x()) / m_pickGrid.cell));
        const int cy = int(std::floor((p.y() - m_pickGrid.bmin.y()) / m_pickGrid.cell));
        if (cx < 0 || cy < 0 || cx >= m_pickGrid.nx || cy >= m_pickGrid.ny) continue;
        for (int idx : m_pickGrid.cells[cy * m_pickGrid.nx + cx]) {
            if (idx < 0 || idx >= int(m_pickProxies.size()) || tested[idx]) continue;
            tested[idx] = 1;
            float tt = 0.0f;
            if (rayIntersectsAabb(ro, rd, m_pickProxies[idx].bmin, m_pickProxies[idx].bmax, tt) && tt < bestT) {
                bestT = tt; bestId = m_pickProxies[idx].id; hit = true;
            }
        }
    }
    if (hit) outId = bestId;
    return hit;
}

bool PCB3DView::projectWorldToScreen(const QVector3D& worldPos, QPointF& outScreen) const {
    const QVector4D clip = m_projection * currentViewMatrix() * QVector4D(worldPos, 1.0f);
    if (std::abs(clip.w()) < 1e-8f) return false;
    const QVector3D ndc = (clip / clip.w()).toVector3D();
    if (ndc.z() < -1.0f || ndc.z() > 1.0f) return false;
    outScreen.setX((ndc.x() * 0.5f + 0.5f) * width());
    outScreen.setY((1.0f - (ndc.y() * 0.5f + 0.5f)) * height());
    return true;
}

void PCB3DView::drawHoverOverlay(QPainter& p) {
    const bool hasDrc = m_showDrcMarkers && !m_drcViolations.isEmpty();
    if (!m_showHoverInfo && m_selectedId.isNull() && m_highlightedNet.isEmpty() && m_clipAxis == 0 && !hasDrc)
        return;
    p.setRenderHint(QPainter::Antialiasing, true);

    // 0. Cross-section clipping plane visual frame
    if (m_clipAxis >= 1 && m_clipAxis <= 3) {
        QVector3D q[4];
        const float zLo = m_boundsMin.z() - m_explodeAmount - 1.5f;
        const float zHi = m_boundsMax.z() + m_explodeAmount + 1.5f;
        if (m_clipAxis == 1) {
            const float x = m_boundsMin.x() + (m_boundsMax.x() - m_boundsMin.x()) * m_clipPos;
            q[0] = {x, m_boundsMin.y() - 2.0f, zLo};
            q[1] = {x, m_boundsMax.y() + 2.0f, zLo};
            q[2] = {x, m_boundsMax.y() + 2.0f, zHi};
            q[3] = {x, m_boundsMin.y() - 2.0f, zHi};
        } else if (m_clipAxis == 2) {
            const float y = m_boundsMin.y() + (m_boundsMax.y() - m_boundsMin.y()) * m_clipPos;
            q[0] = {m_boundsMin.x() - 2.0f, y, zLo};
            q[1] = {m_boundsMax.x() + 2.0f, y, zLo};
            q[2] = {m_boundsMax.x() + 2.0f, y, zHi};
            q[3] = {m_boundsMin.x() - 2.0f, y, zHi};
        } else {
            const float z = (m_boundsMin.z() - m_explodeAmount) +
                            ((m_boundsMax.z() + m_explodeAmount) - (m_boundsMin.z() - m_explodeAmount)) * m_clipPos;
            q[0] = {m_boundsMin.x() - 2.0f, m_boundsMin.y() - 2.0f, z};
            q[1] = {m_boundsMax.x() + 2.0f, m_boundsMin.y() - 2.0f, z};
            q[2] = {m_boundsMax.x() + 2.0f, m_boundsMax.y() + 2.0f, z};
            q[3] = {m_boundsMin.x() - 2.0f, m_boundsMax.y() + 2.0f, z};
        }
        QPolygonF poly;
        for (int i = 0; i < 4; ++i) {
            QPointF sp;
            if (projectWorldToScreen(q[i], sp)) poly.append(sp);
        }
        if (poly.size() == 4) {
            p.setPen(QPen(QColor(0, 225, 255, 210), 1.6, Qt::DashLine));
            p.setBrush(QColor(0, 225, 255, 18));
            p.drawPolygon(poly);
        }
    }

    // 0b. 3D DRC Violation Markers (spatially clustered for crisp readability & 60fps)
    if (hasDrc) {
        int errCount = 0, warnCount = 0;
        const bool hasBounds = (m_boundsMax.x() > m_boundsMin.x() + 1.0f &&
                                m_boundsMax.y() > m_boundsMin.y() + 1.0f);
        struct DrcCluster {
            const DRCViolation* rep = nullptr;
            int count = 0;
            bool hasErr = false;
        };
        constexpr float kCellMm = 4.5f;
        QHash<quint64, DrcCluster> clusters;
        clusters.reserve(std::min<int>(m_drcViolations.size(), 256));
        for (const DRCViolation& v : m_drcViolations) {
            const bool isErr = (v.severity() == DRCViolation::Error);
            if (isErr) ++errCount; else ++warnCount;
            const QPointF loc = v.location();
            const float wx = float(loc.x());
            const float wy = float(-loc.y());
            if (hasBounds) {
                if (wx < m_boundsMin.x() - 4.0f || wx > m_boundsMax.x() + 4.0f ||
                    wy < m_boundsMin.y() - 4.0f || wy > m_boundsMax.y() + 4.0f) {
                    continue;
                }
            }
            const qint32 gx = qint32(std::floor(wx / kCellMm));
            const qint32 gy = qint32(std::floor(wy / kCellMm));
            const quint64 key = (quint64(quint32(gx)) << 32) | quint64(quint32(gy));
            auto it = clusters.find(key);
            if (it == clusters.end()) {
                clusters.insert(key, DrcCluster{&v, 1, isErr});
            } else {
                ++it->count;
                if (isErr && !it->hasErr) {
                    it->hasErr = true;
                    it->rep = &v;
                }
            }
        }

        // Prioritize error clusters first, then larger clusters, capped at 64 pins
        QVector<DrcCluster> ordered;
        ordered.reserve(clusters.size());
        for (auto it = clusters.constBegin(); it != clusters.constEnd(); ++it)
            ordered.push_back(it.value());
        std::sort(ordered.begin(), ordered.end(), [](const DrcCluster& a, const DrcCluster& b) {
            if (a.hasErr != b.hasErr) return a.hasErr > b.hasErr;
            return a.count > b.count;
        });
        constexpr int kMaxPins = 64;
        if (ordered.size() > kMaxPins) ordered.resize(kMaxPins);

        const QString summary = QStringLiteral("DRC: %1 err · %2 warn").arg(errCount).arg(warnCount);
        QRectF sr = p.fontMetrics().boundingRect(summary).adjusted(-10, -5, 10, 5);
        sr.moveTopRight(QPointF(width() - 92.0, 14.0));

        QVector<QRectF> placedLabels;
        placedLabels.push_back(sr.adjusted(-8, -8, 8, 8));
        QSet<QString> labeledTypes;
        const float zBase = kCopperZTop + kCopperThickness + 0.08f + 0.46f * m_explodeAmount;
        const float zPin = zBase + 4.2f;

        for (const DrcCluster& cl : ordered) {
            const DRCViolation& v = *cl.rep;
            const bool isErr = cl.hasErr;
            const QPointF loc = v.location();
            QPointF sBase, sPin;
            if (!projectWorldToScreen(QVector3D(float(loc.x()), float(-loc.y()), zBase), sBase) ||
                !projectWorldToScreen(QVector3D(float(loc.x()), float(-loc.y()), zPin), sPin)) {
                continue;
            }
            const QColor col = isErr ? QColor(255, 72, 72, 240) : QColor(255, 195, 55, 235);
            const QColor glow = isErr ? QColor(255, 72, 72, 70) : QColor(255, 195, 55, 65);
            p.setPen(Qt::NoPen);
            p.setBrush(glow);
            p.drawEllipse(sBase, 8.5, 8.5);
            p.setPen(QPen(col, 1.8));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(sBase, 4.8, 4.8);
            p.drawLine(sBase, sPin);
            p.setBrush(col);
            p.drawEllipse(sPin, 3.6, 3.6);

            // Non-overlapping callout pills (up to 6, preferring distinct types first)
            if (placedLabels.size() < 7) {
                const QString baseTag = v.typeString();
                if (placedLabels.size() >= 4 && labeledTypes.contains(baseTag)) continue;
                const QString tag = (cl.count > 1)
                    ? QStringLiteral("%1 (×%2)").arg(baseTag).arg(cl.count)
                    : baseTag;
                QRectF tr = p.fontMetrics().boundingRect(tag).adjusted(-6, -2, 6, 2);
                tr.moveBottomLeft(QPointF(sPin.x() + 6.0, sPin.y() - 2.0));
                if (tr.left() < 8 || tr.right() > width() - 8 || tr.top() < 8 || tr.bottom() > height() - 40)
                    continue;
                bool overlaps = false;
                for (const QRectF& ex : placedLabels) {
                    if (ex.adjusted(-6, -6, 6, 6).intersects(tr)) { overlaps = true; break; }
                }
                if (!overlaps) {
                    placedLabels.push_back(tr);
                    labeledTypes.insert(baseTag);
                    p.setPen(QPen(col, 1.0));
                    p.setBrush(QColor(18, 16, 22, 224));
                    p.drawRoundedRect(tr, 3.0, 3.0);
                    p.setPen(QColor(255, 235, 235));
                    p.drawText(tr, Qt::AlignCenter, tag);
                }
            }
        }
        p.setPen(QPen(errCount > 0 ? QColor(255, 85, 85, 220) : QColor(255, 195, 60, 220), 1.2));
        p.setBrush(QColor(22, 18, 26, 228));
        p.drawRoundedRect(sr, 5.0, 5.0);
        p.setPen(errCount > 0 ? QColor(255, 160, 160) : QColor(255, 225, 140));
        p.drawText(sr, Qt::AlignCenter, summary);
    }

    // 1. 3D Net Highlight (zero-rebuild projected overlay for traces & pads on m_highlightedNet)
    if (!m_highlightedNet.isEmpty()) {
        p.setPen(QPen(QColor(0, 225, 255, 95), 5.0, Qt::SolidLine, Qt::RoundCap));
        for (const NetSeg& ns : m_netSegs) {
            if (ns.net != m_highlightedNet) continue;
            const float dz = ns.explodeFactor * m_explodeAmount;
            QPointF sa, sb;
            if (projectWorldToScreen(QVector3D(ns.a.x(), ns.a.y(), ns.a.z() + dz), sa) &&
                projectWorldToScreen(QVector3D(ns.b.x(), ns.b.y(), ns.b.z() + dz), sb)) {
                p.drawLine(sa, sb);
            }
        }
        p.setPen(QPen(QColor(160, 250, 255, 240), 2.0, Qt::SolidLine, Qt::RoundCap));
        for (const NetSeg& ns : m_netSegs) {
            if (ns.net != m_highlightedNet) continue;
            const float dz = ns.explodeFactor * m_explodeAmount;
            QPointF sa, sb;
            if (projectWorldToScreen(QVector3D(ns.a.x(), ns.a.y(), ns.a.z() + dz), sa) &&
                projectWorldToScreen(QVector3D(ns.b.x(), ns.b.y(), ns.b.z() + dz), sb)) {
                p.drawLine(sa, sb);
            }
        }
        p.setBrush(QColor(255, 220, 90, 210));
        p.setPen(QPen(QColor(0, 225, 255, 235), 1.4));
        for (const NetPad& np : m_netPads) {
            if (np.net != m_highlightedNet) continue;
            const float dz = np.explodeFactor * m_explodeAmount;
            QPointF sp;
            if (projectWorldToScreen(QVector3D(np.pos.x(), np.pos.y(), np.pos.z() + dz), sp)) {
                p.drawEllipse(sp, 4.5, 4.5);
            }
        }
    }

    // 2. 3D Wireframe Highlight + HUD badge for selected (amber) & hovered (cyan) component
    auto drawProxyHighlight = [&](const QUuid& targetId, const QColor& stroke, const QColor& textCol) {
        if (targetId.isNull()) return;
        const PickProxy* target = nullptr;
        for (const PickProxy& pr : m_pickProxies) {
            if (pr.id == targetId) { target = &pr; break; }
        }
        if (!target) return;
        const float dz = target->explodeFactor * m_explodeAmount;
        QPointF corners[8];
        bool ok[8] = {};
        QPointF mn(1e9, 1e9), mx(-1e9, -1e9);
        int validCount = 0;
        for (int i = 0; i < 8; ++i) {
            const QVector3D c(
                (i & 1) ? target->bmax.x() : target->bmin.x(),
                (i & 2) ? target->bmax.y() : target->bmin.y(),
                ((i & 4) ? target->bmax.z() : target->bmin.z()) + dz);
            ok[i] = projectWorldToScreen(c, corners[i]);
            if (ok[i]) {
                mn.setX(std::min(mn.x(), corners[i].x()));
                mn.setY(std::min(mn.y(), corners[i].y()));
                mx.setX(std::max(mx.x(), corners[i].x()));
                mx.setY(std::max(mx.y(), corners[i].y()));
                ++validCount;
            }
        }
        if (validCount < 2) return;
        static constexpr int kEdges[12][2] = {
            {0,1},{1,3},{3,2},{2,0},
            {4,5},{5,7},{7,6},{6,4},
            {0,4},{1,5},{2,6},{3,7}
        };
        p.setPen(QPen(stroke, 1.8, Qt::SolidLine));
        for (int e = 0; e < 12; ++e) {
            if (ok[kEdges[e][0]] && ok[kEdges[e][1]])
                p.drawLine(corners[kEdges[e][0]], corners[kEdges[e][1]]);
        }
        QString label = m_componentRefs.value(targetId, QStringLiteral("Component"));
        if (!target->primaryNet.isEmpty()) label += QStringLiteral(" · ") + target->primaryNet;
        QRectF textRect = p.fontMetrics().boundingRect(label).adjusted(-9, -4, 9, 4);
        textRect.moveBottomLeft(QPointF(mn.x(), mn.y() - 6.0));
        if (textRect.top() < 4.0) textRect.moveTop(mx.y() + 6.0);
        p.setPen(QPen(stroke, 1.0));
        p.setBrush(QColor(14, 20, 28, 228));
        p.drawRoundedRect(textRect, 4.0, 4.0);
        p.setPen(textCol);
        p.drawText(textRect, Qt::AlignCenter, label);
    };

    if (!m_selectedId.isNull())
        drawProxyHighlight(m_selectedId, QColor(255, 195, 70, 235), QColor(255, 225, 140));
    if (m_showHoverInfo && !m_hoverId.isNull() && m_hoverId != m_selectedId)
        drawProxyHighlight(m_hoverId, QColor(110, 215, 255, 230), QColor(180, 238, 255));
}

void PCB3DView::saveViewBookmark(int slot) {
    if (slot < 1 || slot > 9) return;
    m_bookmarkRot[slot] = m_rotation;
    m_bookmarkPan[slot] = m_pan;
    m_bookmarkZoom[slot] = m_zoom;
    Q_EMIT statusUpdated(QStringLiteral("View %1 saved").arg(slot));
}

void PCB3DView::loadViewBookmark(int slot) {
    if (slot < 1 || slot > 9) return;
    if (!m_bookmarkRot.contains(slot) || !m_bookmarkPan.contains(slot) || !m_bookmarkZoom.contains(slot)) {
        Q_EMIT statusUpdated(QStringLiteral("View %1 is empty").arg(slot));
        return;
    }
    startCameraTransition(m_bookmarkRot.value(slot), m_bookmarkZoom.value(slot), m_bookmarkPan.value(slot));
    Q_EMIT statusUpdated(QStringLiteral("View %1 loaded").arg(slot));
}

PCB3DView::ObjMesh PCB3DView::loadOBJ(const QString& path) {
    if (path.isEmpty()) return {};
    const QString finalPath = resolveModelPath(path);
    if (finalPath.isEmpty()) return {};
    if (m_objCache.contains(finalPath)) return m_objCache[finalPath];
    if (m_objCache.contains(path)) return m_objCache[path];

    QFile file(finalPath);
    if (!file.open(QIODevice::ReadOnly)) {
        ObjMesh out;
        m_objCache[finalPath] = out;
        m_objCache[path] = out;
        return out;
    }
    const QByteArray rawBytes = file.readAll();
    const QString ext = QFileInfo(finalPath).suffix().toLower();
    ObjMesh out;
    if (ext == "stl") out = loadStlMeshFromBytes(rawBytes);
    else {
        const QString text = QString::fromUtf8(rawBytes);
        if (ext == "obj") out = loadObjMeshFromText(text);
        else if (ext == "wrl" || ext == "vrml") out = loadVrmlMeshFromText(text);
        else if (ext == "step" || ext == "stp") out = loadStepMeshFromText(text);
        else if (ext == "igs" || ext == "iges") out = loadIgesMeshFromText(text);
        else out = loadObjMeshFromText(text);
    }
    m_objCache[finalPath] = out;
    m_objCache[path] = out;
    return out;
}

PCB3DView::ObjMesh PCB3DView::loadObjMeshFromText(const QString& text) const {
    ObjMesh out;
    QVector<QVector3D> temp;
    const QStringList lines = text.split('\n');
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        const QStringList parts = line.split(' ', Qt::SkipEmptyParts);
        if (parts.isEmpty()) continue;
        if (parts[0] == "v" && parts.size() >= 4) {
            const QVector3D p(parts[1].toFloat(), parts[2].toFloat(), parts[3].toFloat());
            if (isFinite3(p)) temp.push_back(p);
            continue;
        }
        if (parts[0] != "f" || parts.size() < 4) continue;
        auto idx = [&](int p) { return parts[p].split('/')[0].toInt() - 1; };
        for (int i = 1; i <= parts.size() - 3; ++i) {
            QVector3D a = temp.value(idx(1));
            QVector3D b = temp.value(idx(i + 1));
            QVector3D c = temp.value(idx(i + 2));
            QVector3D n = QVector3D::normal(a, b, c);
            out.vertices.push_back({a, n});
            out.vertices.push_back({b, n});
            out.vertices.push_back({c, n});
        }
    }
    return out;
}

PCB3DView::ObjMesh PCB3DView::loadVrmlMeshFromText(const QString& text) const {
    ObjMesh out;
    // KiCad VRML 2.0 models are authored in 0.1-inch units (1 VRML unit = 2.54 mm).
    const bool isKiCadVrml = text.contains("VRML V2.0", Qt::CaseInsensitive);
    const float unitScale = isKiCadVrml ? 2.54f : 1.0f;

    static const QRegularExpression pointBlockRe(
        "point\\s*\\[([^\\]]+)\\]",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression coordIndexRe(
        "coordIndex\\s*\\[([^\\]]+)\\]",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression numRe("([\\-+]?\\d+(?:\\.\\d+)?(?:[EeDd][\\-+]?\\d+)?)");
    static const QRegularExpression idxRe("-?\\d+");

    QVector<QRegularExpressionMatch> pointMatches;
    QRegularExpressionMatchIterator pit = pointBlockRe.globalMatch(text);
    while (pit.hasNext()) pointMatches.push_back(pit.next());
    if (pointMatches.isEmpty()) return out;

    QVector<QRegularExpressionMatch> idxMatches;
    QRegularExpressionMatchIterator cit = coordIndexRe.globalMatch(text);
    while (cit.hasNext()) idxMatches.push_back(cit.next());

    for (int s = 0; s < pointMatches.size(); ++s) {
        QVector<QVector3D> points;
        QRegularExpressionMatchIterator nit = numRe.globalMatch(pointMatches[s].captured(1));
        QVector<float> nums;
        while (nit.hasNext()) {
            bool ok = false;
            const double v = nit.next().captured(1).toDouble(&ok);
            if (ok && std::isfinite(v)) nums.push_back(float(v * unitScale));
        }
        points.reserve(nums.size() / 3);
        for (int i = 0; i + 2 < nums.size(); i += 3)
            points.push_back(QVector3D(nums[i], nums[i + 1], nums[i + 2]));
        if (points.isEmpty()) continue;

        if (s >= idxMatches.size()) {
            for (int i = 0; i + 2 < points.size(); i += 3) {
                const QVector3D n = QVector3D::normal(points[i], points[i + 1], points[i + 2]);
                out.vertices.push_back({points[i], n});
                out.vertices.push_back({points[i + 1], n});
                out.vertices.push_back({points[i + 2], n});
            }
            continue;
        }
        QVector<int> face;
        auto emitFace = [&]() {
            if (face.size() < 3) return;
            const int i0 = face[0];
            for (int k = 1; k + 1 < face.size(); ++k) {
                const int i1 = face[k];
                const int i2 = face[k + 1];
                if (i0 < 0 || i1 < 0 || i2 < 0 ||
                    i0 >= points.size() || i1 >= points.size() || i2 >= points.size()) continue;
                const QVector3D n = QVector3D::normal(points[i0], points[i1], points[i2]);
                out.vertices.push_back({points[i0], n});
                out.vertices.push_back({points[i1], n});
                out.vertices.push_back({points[i2], n});
            }
        };
        QRegularExpressionMatchIterator iit = idxRe.globalMatch(idxMatches[s].captured(1));
        while (iit.hasNext()) {
            const int idx = iit.next().captured(0).toInt();
            if (idx == -1) {
                emitFace();
                face.clear();
            } else {
                face.push_back(idx);
            }
        }
        emitFace();
    }
    return out;
}

PCB3DView::ObjMesh PCB3DView::loadStlMeshFromBytes(const QByteArray& bytes) const {
    ObjMesh out;
    if (bytes.size() < 15) return out;
    // Detect binary STL: 80-byte header + uint32 triCount + 50 bytes/tri
    bool isBinary = false;
    if (bytes.size() >= 84) {
        uint32_t triCount = 0;
        std::memcpy(&triCount, bytes.constData() + 80, sizeof(uint32_t));
        if (triCount > 0 && triCount < 2000000 &&
            qint64(84) + qint64(triCount) * 50 == bytes.size()) {
            isBinary = true;
            out.vertices.reserve(int(triCount) * 3);
            const char* ptr = bytes.constData() + 84;
            for (uint32_t t = 0; t < triCount; ++t, ptr += 50) {
                float f[12];
                std::memcpy(f, ptr, 48);
                const QVector3D a(f[3], f[4], f[5]);
                const QVector3D b(f[6], f[7], f[8]);
                const QVector3D c(f[9], f[10], f[11]);
                if (!isFinite3(a) || !isFinite3(b) || !isFinite3(c)) continue;
                QVector3D n(f[0], f[1], f[2]);
                if (!isFinite3(n) || n.lengthSquared() < 1e-8f) n = QVector3D::normal(a, b, c);
                else n.normalize();
                out.vertices.push_back({a, n});
                out.vertices.push_back({b, n});
                out.vertices.push_back({c, n});
            }
        }
    }
    if (isBinary) return out;

    // ASCII STL fallback
    const QString text = QString::fromUtf8(bytes);
    const QStringList lines = text.split('\n');
    QVector3D tri[3];
    int vIdx = 0;
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (!line.startsWith("vertex ", Qt::CaseInsensitive)) continue;
        const QStringList p = line.split(' ', Qt::SkipEmptyParts);
        if (p.size() < 4) continue;
        tri[vIdx++] = QVector3D(p[1].toFloat(), p[2].toFloat(), p[3].toFloat());
        if (vIdx == 3) {
            if (isFinite3(tri[0]) && isFinite3(tri[1]) && isFinite3(tri[2])) {
                const QVector3D n = QVector3D::normal(tri[0], tri[1], tri[2]);
                out.vertices.push_back({tri[0], n});
                out.vertices.push_back({tri[1], n});
                out.vertices.push_back({tri[2], n});
            }
            vIdx = 0;
        }
    }
    return out;
}

PCB3DView::ObjMesh PCB3DView::loadStepMeshFromText(const QString& text) const {
    ObjMesh out;
    QVector<QVector3D> points;
    static const QRegularExpression ptRe(
        "CARTESIAN_POINT\\s*\\([^\\(]*\\(\\s*([\\-+0-9.EeDd]+)\\s*,\\s*([\\-+0-9.EeDd]+)\\s*,\\s*([\\-+0-9.EeDd]+)\\s*\\)\\s*\\)",
        QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator it = ptRe.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        auto cvt = [](QString s) {
            s.replace('D', 'E');
            s.replace('d', 'e');
            bool ok = false;
            const double v = s.toDouble(&ok);
            return (ok && std::isfinite(v)) ? v : 0.0;
        };
        points.push_back(QVector3D(float(cvt(m.captured(1))), float(cvt(m.captured(2))), float(cvt(m.captured(3)))));
        if (points.size() >= 10000) break;
    }
    if (points.isEmpty()) return out;

    // STEP Triangulated Mesh Index Parsing (AP214 / AP242)
    static const QRegularExpression triRe(
        "TRIANGULATED_FACE\\s*\\([^,]+,\\s*\\([^\\)]+\\),\\s*\\(\\s*([0-9\\s,]+)\\s*\\)",
        QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator triIt = triRe.globalMatch(text);
    bool parsedTriangles = false;

    while (triIt.hasNext()) {
        const QRegularExpressionMatch m = triIt.next();
        const QStringList idxTokens = m.captured(1).split(QRegularExpression("[\\s,]+"), Qt::SkipEmptyParts);
        QVector<int> triIndices;
        for (const QString& tok : idxTokens) {
            bool ok = false;
            int val = tok.toInt(&ok);
            if (ok && val > 0 && val <= points.size()) {
                triIndices.push_back(val - 1);
            }
        }
        for (int k = 0; k + 2 < triIndices.size(); k += 3) {
            QVector3D p0 = points[triIndices[k]];
            QVector3D p1 = points[triIndices[k+1]];
            QVector3D p2 = points[triIndices[k+2]];
            QVector3D n = QVector3D::normal(p0, p1, p2);
            out.vertices.push_back({p0, n});
            out.vertices.push_back({p1, n});
            out.vertices.push_back({p2, n});
            parsedTriangles = true;
        }
    }

    if (parsedTriangles && !out.vertices.isEmpty()) {
        return out;
    }

    // Convex Hull / Bounding Box Mesh fallback for STEP files
    QVector3D pmin(1e9f, 1e9f, 1e9f), pmax(-1e9f, -1e9f, -1e9f);
    for (const QVector3D& p : points) {
        pmin.setX(std::min(pmin.x(), p.x())); pmin.setY(std::min(pmin.y(), p.y())); pmin.setZ(std::min(pmin.z(), p.z()));
        pmax.setX(std::max(pmax.x(), p.x())); pmax.setY(std::max(pmax.y(), p.y())); pmax.setZ(std::max(pmax.z(), p.z()));
    }
    const float span = (pmax - pmin).length();
    const float h = std::max(0.02f, span * 0.003f);
    for (const QVector3D& p : points) {
        const QVector3D a = p + QVector3D(-h, -h, -h);
        const QVector3D b = p + QVector3D( h, -h, -h);
        const QVector3D c = p + QVector3D( h,  h, -h);
        const QVector3D d = p + QVector3D(-h,  h, -h);
        const QVector3D e = p + QVector3D(-h, -h,  h);
        const QVector3D f = p + QVector3D( h, -h,  h);
        const QVector3D g = p + QVector3D( h,  h,  h);
        const QVector3D q = p + QVector3D(-h,  h,  h);
        appendQuad(out.vertices, e, f, g, q, {0, 0, 1});
        appendQuad(out.vertices, a, b, f, e, {0, -1, 0});
        appendQuad(out.vertices, b, c, g, f, {1, 0, 0});
        appendQuad(out.vertices, c, d, q, g, {0, 1, 0});
        appendQuad(out.vertices, d, a, e, q, {-1, 0, 0});
        appendQuad(out.vertices, a, d, c, b, {0, 0, -1});
    }
    return out;
}

PCB3DView::ObjMesh PCB3DView::loadIgesMeshFromText(const QString& text) const {
    ObjMesh out;
    QVector<QVector3D> points;
    const QStringList lines = text.split('\n');
    static const QRegularExpression numRe("([\\-+]?\\d+(?:\\.\\d+)?(?:[EeDd][\\-+]?\\d+)?)");
    for (const QString& line : lines) {
        if (!line.contains(',')) continue;
        QRegularExpressionMatchIterator it = numRe.globalMatch(line);
        QVector<double> nums;
        while (it.hasNext()) {
            QString t = it.next().captured(1);
            t.replace('D', 'E');
            t.replace('d', 'e');
            bool ok = false;
            const double v = t.toDouble(&ok);
            if (ok && std::isfinite(v)) nums.push_back(v);
        }
        for (int i = 0; i + 2 < nums.size(); i += 3) {
            points.push_back(QVector3D(float(nums[i]), float(nums[i + 1]), float(nums[i + 2])));
            if (points.size() >= 2500) break;
        }
        if (points.size() >= 2500) break;
    }
    if (points.isEmpty()) return out;
    QVector3D pmin(1e9f, 1e9f, 1e9f), pmax(-1e9f, -1e9f, -1e9f);
    for (const QVector3D& p : points) {
        pmin.setX(std::min(pmin.x(), p.x())); pmin.setY(std::min(pmin.y(), p.y())); pmin.setZ(std::min(pmin.z(), p.z()));
        pmax.setX(std::max(pmax.x(), p.x())); pmax.setY(std::max(pmax.y(), p.y())); pmax.setZ(std::max(pmax.z(), p.z()));
    }
    const float span = (pmax - pmin).length();
    const float h = std::max(0.02f, span * 0.0025f);
    for (const QVector3D& p : points) {
        const QVector3D a = p + QVector3D(-h, -h, -h);
        const QVector3D b = p + QVector3D( h, -h, -h);
        const QVector3D c = p + QVector3D( h,  h, -h);
        const QVector3D d = p + QVector3D(-h,  h, -h);
        const QVector3D e = p + QVector3D(-h, -h,  h);
        const QVector3D f = p + QVector3D( h, -h,  h);
        const QVector3D g = p + QVector3D( h,  h,  h);
        const QVector3D q = p + QVector3D(-h,  h,  h);
        appendQuad(out.vertices, e, f, g, q, {0, 0, 1});
        appendQuad(out.vertices, a, b, f, e, {0, -1, 0});
        appendQuad(out.vertices, b, c, g, f, {1, 0, 0});
        appendQuad(out.vertices, c, d, q, g, {0, 1, 0});
        appendQuad(out.vertices, d, a, e, q, {-1, 0, 0});
        appendQuad(out.vertices, a, d, c, b, {0, 0, -1});
    }
    return out;
}

QString PCB3DView::expandModelEnvVars(const QString& rawPath) const {
    QString out = rawPath.trimmed();
    if (out.isEmpty()) return out;
    static const QRegularExpression braceVar("\\$\\{([^}]+)\\}");
    QRegularExpressionMatch m = braceVar.match(out);
    while (m.hasMatch()) {
        const QString var = m.captured(1).trimmed();
        const QString val = qEnvironmentVariable(var.toUtf8().constData());
        out.replace(m.capturedStart(0), m.capturedLength(0), val);
        m = braceVar.match(out);
    }
    static const QRegularExpression plainVar("\\$([A-Za-z_][A-Za-z0-9_]*)");
    m = plainVar.match(out);
    while (m.hasMatch()) {
        const QString var = m.captured(1).trimmed();
        const QString val = qEnvironmentVariable(var.toUtf8().constData());
        out.replace(m.capturedStart(0), m.capturedLength(0), val);
        m = plainVar.match(out);
    }
    return QDir::cleanPath(QDir::fromNativeSeparators(out));
}

QStringList PCB3DView::modelSearchRoots() const {
    QStringList roots;
    auto appendRoot = [&roots](const QString& p) {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(p.trimmed()));
        if (clean.isEmpty()) return;
        if (!QFileInfo(clean).isDir()) return;
        if (!roots.contains(clean, Qt::CaseInsensitive)) roots.push_back(clean);
    };
    for (const QString& p : ConfigManager::instance().modelPaths()) appendRoot(p);
    appendRoot(qEnvironmentVariable("KISYS3DMOD"));
    for (int v = 5; v <= 9; ++v)
        appendRoot(qEnvironmentVariable(QString("KICAD%1_3DMODEL_DIR").arg(v).toUtf8().constData()));
    appendRoot(QStringLiteral("/usr/share/kicad/3dmodels"));
    appendRoot(QStringLiteral("/usr/local/share/kicad/3dmodels"));
    return roots;
}

QString PCB3DView::resolveModelPath(const QString& rawPath) const {
    const QString expanded = expandModelEnvVars(rawPath);
    if (expanded.isEmpty()) return QString();
    auto pickExisting = [](const QString& p) -> QString {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(p));
        QFileInfo fi(clean);
        if (fi.exists() && fi.isFile()) return fi.absoluteFilePath();
        const QString suffix = fi.suffix().toLower();
        if (suffix == "wrl" || suffix == "step" || suffix == "stp" || suffix == "stl") {
            for (const char* altExt : {".wrl", ".stl", ".obj", ".step", ".stp"}) {
                const QString altPath = fi.path() + "/" + fi.completeBaseName() + QString::fromLatin1(altExt);
                QFileInfo altFi(altPath);
                if (altFi.exists() && altFi.isFile()) return altFi.absoluteFilePath();
            }
        }
        return QString();
    };
    if (QFileInfo(expanded).isAbsolute()) return pickExisting(expanded);
    {
        const QString local = pickExisting(expanded);
        if (!local.isEmpty()) return local;
    }
    for (const QString& root : modelSearchRoots()) {
        const QString candidate = QDir(root).filePath(expanded);
        const QString found = pickExisting(candidate);
        if (!found.isEmpty()) return found;
    }
    return QString();
}

QVector<PCB3DView::Vertex> PCB3DView::makeBoxVertices(float hx, float hy, float hz) const {
    QVector<Vertex> v;
    QVector3D p000(-hx, -hy, 0.0f), p100(hx, -hy, 0.0f), p110(hx, hy, 0.0f), p010(-hx, hy, 0.0f);
    QVector3D p001(-hx, -hy, hz), p101(hx, -hy, hz), p111(hx, hy, hz), p011(-hx, hy, hz);
    appendQuad(v, p001, p101, p111, p011, {0, 0, 1});
    appendQuad(v, p000, p100, p101, p001, {0, -1, 0});
    appendQuad(v, p100, p110, p111, p101, {1, 0, 0});
    appendQuad(v, p110, p010, p011, p111, {0, 1, 0});
    appendQuad(v, p010, p000, p001, p011, {-1, 0, 0});
    appendQuad(v, p000, p010, p110, p100, {0, 0, -1});
    return v;
}

bool PCB3DView::passesSelectionFilter(QGraphicsItem* item) const {
    if (!m_selectedOnly) return true;
    if (!item) return false;
    if (item->isSelected()) return true;
    QGraphicsItem* p = item->parentItem();
    while (p) {
        if (p->isSelected()) return true;
        p = p->parentItem();
    }
    return false;
}

void PCB3DView::mousePressEvent(QMouseEvent* event) {
    setFocus(Qt::MouseFocusReason);
    m_inertiaTimer.stop();
    m_velYaw = m_velPitch = 0.0f;
    m_lastPos = event->pos();
    if (event->button() == Qt::LeftButton) {
        if (handleTriadClick(event->pos())) return;
        m_leftPressed = true;
        m_pressPos = event->pos();
    }
}

void PCB3DView::mouseMoveEvent(QMouseEvent* event) {
    const int dx = int(event->position().x()) - m_lastPos.x();
    const int dy = int(event->position().y()) - m_lastPos.y();
    if (event->buttons() & Qt::LeftButton) {
        beginInteractiveRender();
        m_cameraAnimTimer.stop();
        const float yaw = 0.45f * dx;
        const float pitch = 0.45f * dy;
        m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), yaw) * m_rotation;
        m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), pitch) * m_rotation;
        m_velYaw = yaw;
        m_velPitch = pitch;
        update();
    } else if (event->buttons() == Qt::NoButton) {
        updateHover(event->pos());
    }
    m_lastPos = event->pos();
}

void PCB3DView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_leftPressed) {
        m_leftPressed = false;
        if ((event->pos() - m_pressPos).manhattanLength() <= 3) {
            m_velYaw = m_velPitch = 0.0f;
            if (m_measureMode) {
                QVector3D hit;
                if (intersectBoardPlane(event->pos(), hit)) {
                    if (!m_measureHasFirst || m_measureHasSecond) {
                        m_measureP1 = hit;
                        m_measureHasFirst = true;
                        m_measureHasSecond = false;
                        emit measurementUpdated(-1.0);
                    } else {
                        m_measureP2 = hit;
                        m_measureHasSecond = true;
                        const double dist = QLineF(
                            QPointF(m_measureP1.x(), m_measureP1.y()),
                            QPointF(m_measureP2.x(), m_measureP2.y())).length();
                        emit measurementUpdated(dist);
                    }
                    update();
                }
                return;
            }
            QUuid id;
            if (pickAt(event->pos(), id)) {
                setSelectedComponent(id);
                emit componentPicked(id);
            } else {
                // Click on bare copper/pad highlights that net; click on empty board clears selection
                QVector3D hitPt;
                QString pickedNet;
                if (intersectBoardPlane(event->pos(), hitPt)) {
                    float bestD2 = 1.44f; // 1.2 mm pick radius
                    for (const NetPad& np : m_netPads) {
                        const float dx = hitPt.x() - np.pos.x();
                        const float dy = hitPt.y() - np.pos.y();
                        const float d2 = dx * dx + dy * dy;
                        if (d2 < bestD2) { bestD2 = d2; pickedNet = np.net; }
                    }
                    for (const NetSeg& ns : m_netSegs) {
                        const float vx = ns.b.x() - ns.a.x();
                        const float vy = ns.b.y() - ns.a.y();
                        const float l2 = vx * vx + vy * vy;
                        const float t = (l2 > 1e-8f)
                            ? std::clamp(((hitPt.x() - ns.a.x()) * vx + (hitPt.y() - ns.a.y()) * vy) / l2, 0.0f, 1.0f)
                            : 0.0f;
                        const float px = ns.a.x() + t * vx;
                        const float py = ns.a.y() + t * vy;
                        const float d2 = (hitPt.x() - px) * (hitPt.x() - px) + (hitPt.y() - py) * (hitPt.y() - py);
                        if (d2 < bestD2) { bestD2 = d2; pickedNet = ns.net; }
                    }
                }
                m_selectedId = QUuid();
                m_highlightedNet = pickedNet;
                update();
            }
        } else if (std::abs(m_velYaw) + std::abs(m_velPitch) > 0.6f) {
            m_inertiaTimer.start();
        } else {
            m_velYaw = m_velPitch = 0.0f;
        }
    }
}

void PCB3DView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    QUuid id;
    if (pickAt(event->pos(), id)) {
        focusComponent(id);
        emit componentPicked(id);
    } else {
        fitBoard();
    }
}

void PCB3DView::wheelEvent(QWheelEvent* event) {
    beginInteractiveRender();
    m_cameraAnimTimer.stop();
    const float steps = event->angleDelta().y() / 120.0f;
    const float currentDistance = -m_zoom;
    const float factor = std::pow(0.85f, steps);
    const float newDistance = std::clamp(currentDistance * factor, 20.0f, 2000.0f);
    m_zoom = -newDistance;
    Q_EMIT zoomDistanceChanged(newDistance);
    update();
    event->accept();
}

void PCB3DView::keyPressEvent(QKeyEvent* event) {
    if (event->key() >= Qt::Key_1 && event->key() <= Qt::Key_9) {
        const int slot = int(event->key() - Qt::Key_1) + 1;
        if (event->modifiers() & Qt::ControlModifier)
            saveViewBookmark(slot);
        else
            loadViewBookmark(slot);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F) {
        fitBoard();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_R) {
        resetCamera();
        event->accept();
        return;
    }
    const float distance = -m_zoom;
    const float baseStep = std::max(2.0f, distance * 0.05f);
    const float step = event->modifiers().testFlag(Qt::ShiftModifier) ? baseStep * 3.0f : baseStep;
    QVector3D delta(0.0f, 0.0f, 0.0f);
    switch (event->key()) {
    case Qt::Key_Left: delta.setX(step); break;
    case Qt::Key_Right: delta.setX(-step); break;
    case Qt::Key_Up: delta.setY(-step); break;
    case Qt::Key_Down: delta.setY(step); break;
    default:
        QOpenGLWidget::keyPressEvent(event);
        return;
    }
    beginInteractiveRender();
    m_cameraAnimTimer.stop();
    m_pan += delta;
    update();
    event->accept();
}

void PCB3DView::beginInteractiveRender() {
    m_inertiaTimer.stop();
    if (m_renderMode != RenderMode::Fast) {
        m_renderMode = RenderMode::Fast;
    }
    m_interactionTimer.start();
}

void PCB3DView::pollSpaceMouse() {
    if (!m_spaceMouseEnabled || !m_spaceMouseConnected || !m_spnavPollEvent) return;
    bool changed = false;
    SpnavEvent ev;
    int guard = 0;
    while (m_spnavPollEvent(&ev) > 0 && guard < 64) {
        ++guard;
        if (ev.type == kSpnavEventMotion) {
            const float panScale = std::max(0.02f, std::abs(m_zoom) * 0.0012f);
            const float rotScale = 0.02f;
            m_pan += QVector3D(ev.motion.x * panScale, -ev.motion.y * panScale, 0.0f);
            m_zoom += ev.motion.z * 0.12f;
            m_zoom = std::clamp(m_zoom, -2000.0f, -20.0f);
            Q_EMIT zoomDistanceChanged(-m_zoom);
            m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), -ev.motion.rx * rotScale) * m_rotation;
            m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), ev.motion.ry * rotScale) * m_rotation;
            m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(0, 1, 0), ev.motion.rz * rotScale) * m_rotation;
            changed = true;
        } else if (ev.type == kSpnavEventButton) {
            if (ev.button.press && ev.button.bnum == 0) {
                resetCamera();
                changed = true;
            }
        }
    }
    if (changed) update();
}

void PCB3DView::startCameraTransition(const QQuaternion& targetRot, float targetZoom,
                                      const QVector3D& targetPan) {
    m_inertiaTimer.stop();
    m_velYaw = m_velPitch = 0.0f;
    m_rotFrom = m_rotation;
    m_rotTo = targetRot;
    m_zoomFrom = m_zoom;
    m_zoomTo = targetZoom;
    m_panFrom = m_pan;
    m_panTo = targetPan;
    m_cameraAnimT = 0.0f;
    Q_EMIT zoomDistanceChanged(-m_zoom);
    m_cameraAnimTimer.start();
}

void PCB3DView::tickCameraAnimation() {
    const float step = std::clamp(m_frameEmaMs / 320.0f, 0.06f, 0.35f);
    m_cameraAnimT = std::min(1.0f, m_cameraAnimT + step);
    const float s = m_cameraAnimT * m_cameraAnimT * (3.0f - 2.0f * m_cameraAnimT);
    m_rotation = QQuaternion::slerp(m_rotFrom, m_rotTo, s);
    m_zoom = m_zoomFrom + (m_zoomTo - m_zoomFrom) * s;
    m_pan = m_panFrom + (m_panTo - m_panFrom) * s;
    Q_EMIT zoomDistanceChanged(-m_zoom);
    update();
    if (m_cameraAnimT >= 1.0f) m_cameraAnimTimer.stop();
}

void PCB3DView::tickSpinAnimation() {
    if (std::abs(m_spinSpeedDeg) < 1e-6f) {
        m_spinTimer.stop();
        return;
    }
    // Camera-only motion: no scene rebuild required
    m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), m_spinSpeedDeg) * m_rotation;
    update();
}

void PCB3DView::tickInertia() {
    m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(0, 0, 1), m_velYaw) * m_rotation;
    m_rotation = QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), m_velPitch) * m_rotation;
    m_velYaw *= 0.90f;
    m_velPitch *= 0.90f;
    if (std::abs(m_velYaw) + std::abs(m_velPitch) < 0.05f) {
        m_inertiaTimer.stop();
        m_velYaw = m_velPitch = 0.0f;
    }
    update();
}

bool PCB3DView::handleTriadClick(const QPoint& pos) {
    const QPoint c(width() - 54, 54);
    const float scale = 24.0f;
    auto proj = [&](const QVector3D& axis) {
        const QVector3D v = m_rotation.rotatedVector(axis);
        return QPointF(c.x() + v.x() * scale, c.y() - v.y() * scale);
    };
    struct Opt {
        QVector3D axis;
        QQuaternion rot;
    };
    const Opt opts[3] = {
        {QVector3D(1, 0, 0), QQuaternion::fromAxisAndAngle(QVector3D(0, 1, 0), -90.0f)},
        {QVector3D(0, 1, 0), QQuaternion::fromAxisAndAngle(QVector3D(1, 0, 0), 90.0f)},
        {QVector3D(0, 0, 1), QQuaternion()},
    };
    for (const Opt& o : opts) {
        const QPointF p = proj(o.axis);
        if (QLineF(QPointF(pos), p).length() <= 14.0) {
            m_spinTimer.stop();
            m_spinSpeedDeg = 0.0f;
            startCameraTransition(o.rot, m_zoom, m_pan);
            return true;
        }
    }
    return false;
}

void PCB3DView::updateHover(const QPoint& pos) {
    if (m_leftPressed || m_measureMode) {
        if (!m_hoverId.isNull()) {
            m_hoverId = QUuid();
            setCursor(Qt::ArrowCursor);
            update();
        }
        return;
    }
    if (m_hoverThrottle.elapsed() < 30) return;
    m_hoverThrottle.restart();
    QUuid id;
    cpuPickAt(pos, id);
    if (id != m_hoverId) {
        m_hoverId = id;
        setCursor(id.isNull() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        update();
    }
}

QVector3D PCB3DView::unprojectToWorld(const QPoint& p, float ndcZ) const {
    const float x = (2.0f * p.x()) / float(width()) - 1.0f;
    const float y = 1.0f - (2.0f * p.y()) / float(height());
    QVector4D clip(x, y, ndcZ, 1.0f);
    QMatrix4x4 view;
    view.translate(m_pan.x(), m_pan.y(), m_pan.z());
    view.translate(0.0f, 0.0f, m_zoom);
    view.rotate(m_rotation);
    QMatrix4x4 inv = (m_projection * view).inverted();
    QVector4D w = inv * clip;
    if (std::abs(w.w()) < 1e-8f) return QVector3D();
    return (w / w.w()).toVector3D();
}

bool PCB3DView::rayIntersectsAabb(const QVector3D& ro, const QVector3D& rd,
                                  const QVector3D& bmin, const QVector3D& bmax,
                                  float& outT) const {
    float tmin = 0.0f;
    float tmax = 1e30f;
    for (int axis = 0; axis < 3; ++axis) {
        const float origin = ro[axis];
        const float dir = rd[axis];
        if (std::abs(dir) < 1e-9f) {
            if (origin < bmin[axis] || origin > bmax[axis]) return false;
            continue;
        }
        float t1 = (bmin[axis] - origin) / dir;
        float t2 = (bmax[axis] - origin) / dir;
        if (t1 > t2) std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        if (tmin > tmax) return false;
    }
    outT = tmin;
    return true;
}

bool PCB3DView::cpuPickAt(const QPoint& pos, QUuid& outId) const {
    if (std::abs(m_explodeAmount) < 1e-4f && m_pickGrid.valid && cpuPickGridAt(pos, outId)) return true;
    if (m_pickProxies.isEmpty()) return false;
    const QVector3D ro = unprojectToWorld(pos, -1.0f);
    const QVector3D rf = unprojectToWorld(pos, 1.0f);
    const QVector3D rd = (rf - ro).normalized();
    float bestT = 1e30f;
    bool hit = false;
    for (const PickProxy& proxy : m_pickProxies) {
        const float dz = proxy.explodeFactor * m_explodeAmount;
        const QVector3D bmin(proxy.bmin.x(), proxy.bmin.y(), proxy.bmin.z() + dz);
        const QVector3D bmax(proxy.bmax.x(), proxy.bmax.y(), proxy.bmax.z() + dz);
        float t = 0.0f;
        if (rayIntersectsAabb(ro, rd, bmin, bmax, t) && t < bestT) {
            bestT = t;
            outId = proxy.id;
            hit = true;
        }
    }
    return hit;
}

bool PCB3DView::pickAt(const QPoint& pos, QUuid& outId) const {
    if (!m_showComponents) return false;
    if (const_cast<PCB3DView*>(this)->gpuPickAt(pos, outId)) return true;
    return cpuPickAt(pos, outId);
}

bool PCB3DView::intersectBoardPlane(const QPoint& pos, QVector3D& out) const {
    const QVector3D ro = unprojectToWorld(pos, -1.0f);
    const QVector3D rf = unprojectToWorld(pos, 1.0f);
    const QVector3D rd = (rf - ro).normalized();
    if (std::abs(rd.z()) < 1e-8f) return false;
    const float zPlane = kCopperZTop + kCopperThickness;
    const float t = (zPlane - ro.z()) / rd.z();
    if (t < 0.0f) return false;
    out = ro + rd * t;
    return true;
}

void PCB3DView::ensurePickFbo() {
    const int pw = std::max(1, int(width() * devicePixelRatioF()));
    const int ph = std::max(1, int(height() * devicePixelRatioF()));
    if (m_pickFbo && m_pickFbo->size() == QSize(pw, ph)) return;
    delete m_pickFbo;
    m_pickFbo = nullptr;
    QOpenGLFramebufferObjectFormat fmt;
    fmt.setAttachment(QOpenGLFramebufferObject::Depth);
    fmt.setTextureTarget(GL_TEXTURE_2D);
    m_pickFbo = new QOpenGLFramebufferObject(pw, ph, fmt);
    if (!m_pickFbo->isValid()) {
        qWarning() << "PCB3DView: pick FBO incomplete";
        delete m_pickFbo;
        m_pickFbo = nullptr;
    }
}

QMatrix4x4 PCB3DView::currentViewMatrix() const {
    QMatrix4x4 view;
    view.translate(m_pan.x(), m_pan.y(), m_pan.z());
    view.translate(0.0f, 0.0f, m_zoom);
    view.rotate(m_rotation);
    return view;
}

bool PCB3DView::gpuPickAt(const QPoint& pos, QUuid& outId) {
    if (!context() || !isValid() || !m_glSupported) return false;
    if (m_sceneDirty) rebuildSceneCache();
    if (m_componentDraws.isEmpty()) return false;
    makeCurrent();
    ensurePickFbo();
    if (!m_pickFbo || !m_pickShader.isLinked()) {
        doneCurrent();
        return false;
    }
    const int pw = m_pickFbo->width();
    const int ph = m_pickFbo->height();
    if (pw <= 0 || ph <= 0) {
        doneCurrent();
        return false;
    }
    m_pickFbo->bind();
    glViewport(0, 0, pw, ph);
    glDisable(GL_BLEND);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    m_pickIdToUuid.clear();
    m_pickShader.bind();
    m_pickShader.setUniformValue("uView", currentViewMatrix());
    m_pickShader.setUniformValue("uProj", m_projection);
    QOpenGLVertexArrayObject::Binder pickVaoBinder(&m_vao);
    m_staticVbo.bind();
    m_staticEbo.bind();
    m_pickShader.enableAttributeArray(0);
    m_pickShader.setAttributeBuffer(0, GL_FLOAT, 0, 3, sizeof(Vertex));
    int id = 1;
    for (const GpuBatch& b : m_batches) {
        if (b.componentIndex < 0 || b.indexCount <= 0) continue;
        const ComponentDraw& cd = m_componentDraws[b.componentIndex];
        const int rid = id & 0xFF;
        const int gid = (id >> 8) & 0xFF;
        const int bid = (id >> 16) & 0xFF;
        m_pickShader.setUniformValue("uIdColor", QVector3D(rid / 255.0f, gid / 255.0f, bid / 255.0f));
        m_pickShader.setUniformValue("uModel", cd.placement);
        m_pickShader.setUniformValue("uExplodeOffset", b.explodeFactor * m_explodeAmount);
        m_pickIdToUuid[id] = cd.id;
        glDrawElements(GL_TRIANGLES, b.indexCount, GL_UNSIGNED_INT,
                       reinterpret_cast<const void*>(uintptr_t(b.indexFirst) * sizeof(uint32_t)));
        ++id;
    }
    m_pickShader.disableAttributeArray(0);
    m_staticEbo.release();
    m_staticVbo.release();
    m_pickShader.release();
    const int px = std::clamp(int(pos.x() * devicePixelRatioF()), 0, pw - 1);
    const int py = std::clamp(int(pos.y() * devicePixelRatioF()), 0, ph - 1);
    unsigned char rgba[4] = {0, 0, 0, 0};
    glReadPixels(px, ph - 1 - py, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    m_pickFbo->release();
    glViewport(0, 0, std::max(1, int(width() * devicePixelRatioF())),
               std::max(1, int(height() * devicePixelRatioF())));
    glEnable(GL_BLEND);
    doneCurrent();
    const int pickedId = int(rgba[0]) | (int(rgba[1]) << 8) | (int(rgba[2]) << 16);
    if (pickedId <= 0 || !m_pickIdToUuid.contains(pickedId)) return false;
    outId = m_pickIdToUuid.value(pickedId);
    return !outId.isNull();
}

void PCB3DView::drawAxisTriadOverlay(QPainter& p) {
    p.setRenderHint(QPainter::Antialiasing, true);
    const bool lightBg = (m_envPreset == EnvironmentPreset::CleanLight);
    const QPoint c(width() - 56, 56);
    const float scale = 28.0f;
    p.setPen(QPen(lightBg ? QColor(148, 163, 184, 140) : QColor(148, 163, 184, 70), 1.0));
    p.setBrush(lightBg ? QColor(255, 255, 255, 195) : QColor(15, 23, 34, 175));
    p.drawEllipse(c, 40, 40);

    auto proj = [&](const QVector3D& axis) {
        QVector3D v = m_rotation.rotatedVector(axis);
        return QPointF(c.x() + v.x() * scale, c.y() - v.y() * scale);
    };
    struct AxisInfo { QVector3D dir; QColor col; const char* lbl; };
    const AxisInfo axes[3] = {
        { QVector3D(1, 0, 0), QColor(239, 68, 68), "X" },
        { QVector3D(0, 1, 0), QColor(34, 197, 94), "Y" },
        { QVector3D(0, 0, 1), QColor(59, 130, 246), "Z" }
    };
    QFont f = p.font();
    f.setPixelSize(10);
    f.setBold(true);
    p.setFont(f);
    for (const auto& a : axes) {
        const QPointF tip = proj(a.dir);
        p.setPen(QPen(a.col, 2.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(c, tip);
        p.setPen(Qt::NoPen);
        p.setBrush(a.col);
        p.drawEllipse(tip, 7.5, 7.5);
        p.setPen(Qt::white);
        p.drawText(QRectF(tip.x() - 7.5, tip.y() - 7.5, 15.0, 15.0), Qt::AlignCenter, QString::fromLatin1(a.lbl));
    }
    p.setPen(QPen(lightBg ? QColor(100, 116, 139) : QColor(203, 213, 225), 1.0));
    p.setBrush(lightBg ? QColor(241, 245, 249) : QColor(30, 41, 59));
    p.drawEllipse(QPointF(c), 3.5, 3.5);
}

void PCB3DView::drawHudOverlay(QPainter& p) {
    if (!m_backdropEnabled) return;
    p.setRenderHint(QPainter::Antialiasing, true);
    const bool lightBg = (m_envPreset == EnvironmentPreset::CleanLight);
    const QColor pillBg = lightBg ? QColor(255, 255, 255, 210) : QColor(15, 23, 34, 195);
    const QColor pillBorder = lightBg ? QColor(203, 213, 225, 210) : QColor(71, 85, 105, 140);
    const QColor pillText = lightBg ? QColor(30, 41, 59) : QColor(226, 232, 240);

    QFont f = p.font();
    f.setPixelSize(11);
    f.setWeight(QFont::Medium);
    p.setFont(f);

    // Bottom-left board telemetry pill
    const float bw = boardWidthMm();
    const float bh = boardHeightMm();
    const QString info = (bw > 0.1f && bh > 0.1f)
        ? QStringLiteral("%1 × %2 mm  ·  %3 parts  ·  %4  ·  %5")
              .arg(bw, 0, 'f', 1)
              .arg(bh, 0, 'f', 1)
              .arg(componentCount())
              .arg(m_activeFinishLabel)
              .arg(m_orthographic ? QStringLiteral("Ortho") : QStringLiteral("Persp"))
        : QStringLiteral("%1 parts  ·  %2  ·  %3")
              .arg(componentCount())
              .arg(m_activeFinishLabel)
              .arg(m_orthographic ? QStringLiteral("Ortho") : QStringLiteral("Persp"));

    QRectF r = p.fontMetrics().boundingRect(info).adjusted(-10, -5, 10, 5);
    r.moveBottomLeft(QPointF(14, height() - 14));
    p.setPen(QPen(pillBorder, 1.0));
    p.setBrush(pillBg);
    p.drawRoundedRect(r, 6, 6);
    p.setPen(pillText);
    p.drawText(r, Qt::AlignCenter, info);

    // Top-left active mode badge when Clip, Explode, or Measure is active
    QStringList badges;
    if (m_explodeAmount > 0.05f) {
        badges << QStringLiteral("Explode %1 mm").arg(m_explodeAmount, 0, 'f', 1);
    }
    if (m_clipAxis >= 1 && m_clipAxis <= 3) {
        static const char* kAxes[] = {"", "X", "Y", "Z"};
        badges << QStringLiteral("Clip %1 %2%").arg(kAxes[m_clipAxis]).arg(int(std::lround(m_clipPos * 100.0f)));
    }
    if (m_measureMode) {
        badges << QStringLiteral("Measure Mode");
    }
    if (!badges.isEmpty()) {
        const QString badgeText = badges.join(QStringLiteral("  ·  "));
        QRectF br = p.fontMetrics().boundingRect(badgeText).adjusted(-10, -5, 10, 5);
        br.moveTopLeft(QPointF(14, m_showStats ? 126 : 14));
        p.setPen(QPen(QColor(59, 130, 246, 180), 1.0));
        p.setBrush(lightBg ? QColor(239, 246, 255, 225) : QColor(23, 37, 84, 210));
        p.drawRoundedRect(br, 6, 6);
        p.setPen(lightBg ? QColor(29, 78, 216) : QColor(147, 197, 253));
        p.drawText(br, Qt::AlignCenter, badgeText);
    }
}

void PCB3DView::drawGridOverlay(QPainter& p) {
    if (!m_showGrid) return;
    const float minX = m_boundsMin.x();
    const float minY = m_boundsMin.y();
    const float maxX = m_boundsMax.x();
    const float maxY = m_boundsMax.y();
    if (maxX <= minX || maxY <= minY) return;

    auto chooseStep = [](float span) -> float {
        if (span <= 0.0f) return 1.0f;
        const float raw = span / 10.0f;
        const float p10 = std::pow(10.0f, std::floor(std::log10(raw)));
        const float n = raw / p10;
        float m = 1.0f;
        if (n > 5.0f) m = 10.0f;
        else if (n > 2.0f) m = 5.0f;
        else if (n > 1.0f) m = 2.0f;
        return m * p10;
    };
    const float span = std::max(maxX - minX, maxY - minY);
    const float majorStep = chooseStep(span);
    const float minorStep = std::max(majorStep / 5.0f, 0.5f);
    const float zPlane = kCopperZTop + kCopperThickness + 0.002f;

    auto project = [&](const QVector3D& w, QPointF& outPt) -> bool {
        const QMatrix4x4 view = currentViewMatrix();
        const QVector4D clip = m_projection * view * QVector4D(w, 1.0f);
        if (std::abs(clip.w()) < 1e-8f) return false;
        const QVector3D ndc = (clip / clip.w()).toVector3D();
        outPt.setX((ndc.x() * 0.5f + 0.5f) * width());
        outPt.setY((1.0f - (ndc.y() * 0.5f + 0.5f)) * height());
        return true;
    };

    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor minorColor(150, 170, 205, 90);
    const QColor majorColor(205, 220, 245, 150);

    const float startMinorX = std::floor(minX / minorStep) * minorStep;
    const float endMinorX = std::ceil(maxX / minorStep) * minorStep;
    const float startMinorY = std::floor(minY / minorStep) * minorStep;
    const float endMinorY = std::ceil(maxY / minorStep) * minorStep;
    p.setPen(QPen(minorColor, 1.0));
    for (float x = startMinorX; x <= endMinorX + 1e-6f; x += minorStep) {
        QPointF a, b;
        if (project(QVector3D(x, minY, zPlane), a) && project(QVector3D(x, maxY, zPlane), b))
            p.drawLine(a, b);
    }
    for (float y = startMinorY; y <= endMinorY + 1e-6f; y += minorStep) {
        QPointF a, b;
        if (project(QVector3D(minX, y, zPlane), a) && project(QVector3D(maxX, y, zPlane), b))
            p.drawLine(a, b);
    }
    const float startMajorX = std::floor(minX / majorStep) * majorStep;
    const float endMajorX = std::ceil(maxX / majorStep) * majorStep;
    const float startMajorY = std::floor(minY / majorStep) * majorStep;
    const float endMajorY = std::ceil(maxY / majorStep) * majorStep;
    p.setPen(QPen(majorColor, 1.35));
    for (float x = startMajorX; x <= endMajorX + 1e-6f; x += majorStep) {
        QPointF a, b;
        if (project(QVector3D(x, minY, zPlane), a) && project(QVector3D(x, maxY, zPlane), b))
            p.drawLine(a, b);
    }
    for (float y = startMajorY; y <= endMajorY + 1e-6f; y += majorStep) {
        QPointF a, b;
        if (project(QVector3D(minX, y, zPlane), a) && project(QVector3D(maxX, y, zPlane), b))
            p.drawLine(a, b);
    }
}

void PCB3DView::drawMeasurementOverlay(QPainter& p) {
    if (!m_measureMode || !m_measureHasFirst) return;
    auto project = [&](const QVector3D& w, QPointF& outPt) -> bool {
        const QMatrix4x4 view = currentViewMatrix();
        const QVector4D clip = m_projection * view * QVector4D(w, 1.0f);
        if (std::abs(clip.w()) < 1e-8f) return false;
        const QVector3D ndc = (clip / clip.w()).toVector3D();
        outPt.setX((ndc.x() * 0.5f + 0.5f) * width());
        outPt.setY((1.0f - (ndc.y() * 0.5f + 0.5f)) * height());
        return true;
    };
    QPointF p1;
    if (!project(m_measureP1, p1)) return;
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(255, 212, 59), 2.0));
    p.setBrush(QBrush(QColor(255, 212, 59, 140)));
    p.drawEllipse(p1, 4, 4);
    if (!m_measureHasSecond) {
        p.setPen(QPen(QColor(255, 212, 59, 180), 1.0, Qt::DashLine));
        p.drawText(p1 + QPointF(8, -8), "Pick second point");
        return;
    }
    QPointF p2;
    if (!project(m_measureP2, p2)) return;
    p.drawEllipse(p2, 4, 4);
    p.setPen(QPen(QColor(255, 212, 59), 1.5));
    p.drawLine(p1, p2);
    const double dist = QLineF(
        QPointF(m_measureP1.x(), m_measureP1.y()),
        QPointF(m_measureP2.x(), m_measureP2.y())).length();
    const double ddx = std::abs(double(m_measureP2.x() - m_measureP1.x()));
    const double ddy = std::abs(double(m_measureP2.y() - m_measureP1.y()));
    const QString label = QStringLiteral("%1 mm  (dX %2 · dY %3)")
                              .arg(dist, 0, 'f', 3)
                              .arg(ddx, 0, 'f', 2)
                              .arg(ddy, 0, 'f', 2);
    const QPointF mid = (p1 + p2) * 0.5;
    QRectF textRect = p.fontMetrics().boundingRect(label).adjusted(-6, -3, 6, 3);
    textRect.moveCenter(mid + QPointF(0, -12));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(20, 24, 31, 210));
    p.drawRoundedRect(textRect, 4, 4);
    p.setPen(QPen(QColor(255, 232, 140), 1.0));
    p.drawText(textRect, Qt::AlignCenter, label);
}

void PCB3DView::drawStatsOverlay(QPainter& p) {
    p.setRenderHint(QPainter::Antialiasing, true);
    const float fps = m_frameEmaMs > 0.01f ? 1000.0f / m_frameEmaMs : 0.0f;
    const QString line1 = QStringLiteral("%1 FPS · %2 ms/frame")
                              .arg(fps, 0, 'f', 0)
                              .arg(m_frameEmaMs, 0, 'f', 1);
    const QString line2 = QStringLiteral("%1 tris · rebuild %2 ms · %3%4")
                              .arg(m_totalTriangles)
                              .arg(m_rebuildMs, 0, 'f', 1)
                              .arg(m_quality ? "fast" : "full")
                              .arg(m_enhancedLighting ? " · enhanced" : "");
    const QRectF box(10, 10, 336, 108);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(15, 20, 26, 195));
    p.drawRoundedRect(box, 6, 6);
    p.setPen(QColor(160, 220, 170));
    p.drawText(QRectF(18, 14, 320, 18), Qt::AlignLeft, line1);
    p.setPen(QColor(150, 175, 205));
    p.drawText(QRectF(18, 34, 320, 18), Qt::AlignLeft, line2);
    const QRectF graphBox(18, 56, 320, 32);
    p.setPen(QColor(70, 90, 110));
    p.setBrush(QColor(20, 28, 36, 210));
    p.drawRoundedRect(graphBox, 4, 4);
    if (m_frameGraph.size() > 1) {
        float maxMs = 33.0f;
        for (float v : m_frameGraph) maxMs = std::max(maxMs, v);
        const float targetY = graphBox.bottom() - (16.0f / maxMs) * graphBox.height();
        p.setPen(QPen(QColor(255, 210, 90, 140), 1.0, Qt::DotLine));
        p.drawLine(QPointF(graphBox.left(), targetY), QPointF(graphBox.right(), targetY));
        QVector<QPointF> pts;
        pts.reserve(m_frameGraph.size());
        for (int i = 0; i < m_frameGraph.size(); ++i) {
            const float x = graphBox.left() + graphBox.width() * (float(i) / float(m_frameGraph.size() - 1));
            const float y = graphBox.bottom() - std::clamp(m_frameGraph[i] / maxMs, 0.0f, 1.0f) * graphBox.height();
            pts.push_back(QPointF(x, y));
        }
        p.setPen(QPen(QColor(90, 220, 140), 1.6));
        p.drawPolyline(pts.constData(), int(pts.size()));
    }
    p.setPen(QColor(120, 140, 160));
    p.drawText(QRectF(18, 92, 320, 18), Qt::AlignLeft, QStringLiteral("green=frame time · yellow=16.6 ms"));
}

void PCB3DView::drawVignetteOverlay(QPainter& p) {
    // Skip full-viewport alpha-blended gradient fill (was rasterizing 1.6M+ blended pixels per frame
    // through Qt's OpenGL2 paint engine for a <15% subtle tint).
    Q_UNUSED(p);
}

void PCB3DView::checkGl(const char* what) {
    GLenum err = glGetError();
    while (err != GL_NO_ERROR) {
        qWarning() << "PCB3DView: GL error in" << what << ":" << err;
        err = glGetError();
    }
}

// ============================================================================
