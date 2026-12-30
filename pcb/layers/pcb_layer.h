/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PCBLAYER_H
#define PCBLAYER_H

#include <QString>
#include <QColor>
#include <QList>
#include <QMap>
#include <QObject>

class PCBTheme;

// Represents a single PCB layer
class PCBLayer {
public:
    enum LayerType {
        Copper,
        Silkscreen,
        Soldermask,
        Paste,
        Courtyard,
        Fabrication,
        EdgeCuts,
        Drill,
        Adhesive,
        UserDrawings,
        UserComments,
        UserEco,
        Margin,
        Mechanical,
        UserDefined
    };

    enum Side {
        Top,
        Bottom,
        Internal,
        Both  // For vias, edge cuts, etc.
    };

    PCBLayer(int id = 0, const QString& name = "", LayerType type = Copper, Side side = Top);

    // Accessors
    int id() const { return m_id; }
    QString name() const { return m_name; }
    LayerType type() const { return m_type; }
    Side side() const { return m_side; }
    QColor color() const { return m_color; }
    bool isVisible() const { return m_visible; }
    bool isLocked() const { return m_locked; }
    double opacity() const { return m_opacity; }

    // Mutators
    void setName(const QString& name) { m_name = name; }
    void setColor(const QColor& color) { m_color = color; }
    void setVisible(bool visible) { m_visible = visible; }
    void setLocked(bool locked) { m_locked = locked; }
    void setOpacity(double opacity) { m_opacity = qBound(0.0, opacity, 1.0); }

    // Utility
    QString typeString() const;
    QString sideString() const;
    bool isCopperLayer() const { return m_type == Copper; }
    bool isMechanicalLayer() const { return m_type == Mechanical; }
    bool isTopSide() const { return m_side == Top; }
    bool isBottomSide() const { return m_side == Bottom; }

private:
    int m_id;
    QString m_name;
    LayerType m_type;
    Side m_side;
    QColor m_color;
    bool m_visible;
    bool m_locked;
    double m_opacity;
};

// Manages all PCB layers in a design
class PCBLayerManager : public QObject {
    Q_OBJECT

public:
    static PCBLayerManager& instance();

    // Layer access
    const QList<PCBLayer>& layers() const { return m_layers; }
    PCBLayer* layer(int id);
    PCBLayer* layer(const QString& name);
    PCBLayer* activeLayer();
    int activeLayerId() const { return m_activeLayerId; }

    // Layer management
    void setActiveLayer(int id);
    void setActiveLayer(const QString& name);
    void setLayerVisible(int id, bool visible);
    void setLayerLocked(int id, bool locked);
    void toggleLayerVisibility(int id);

    // Copper layer specific
    QList<PCBLayer*> copperLayers();
    int copperLayerCount() const;
    void setCopperLayerCount(int count);

    // Standard layer IDs
    static constexpr int TopCopper = 0;
    static constexpr int BottomCopper = 1;
    static constexpr int TopSilkscreen = 10;
    static constexpr int BottomSilkscreen = 11;
    static constexpr int TopSoldermask = 20;
    static constexpr int BottomSoldermask = 21;
    static constexpr int TopPaste = 30;
    static constexpr int BottomPaste = 31;
    static constexpr int TopAdhesive = 35;
    static constexpr int BottomAdhesive = 36;
    static constexpr int TopCourtyard = 40;
    static constexpr int BottomCourtyard = 41;
    static constexpr int TopFabrication = 45;
    static constexpr int BottomFabrication = 46;
    static constexpr int EdgeCuts = 50;
    static constexpr int UserDrawings = 51;
    static constexpr int UserComments = 52;
    static constexpr int UserEco1 = 53;
    static constexpr int UserEco2 = 54;
    static const int Margin = 55;
    static const int Drills = 60;
    static const int User1 = 70;
    static const int User2 = 71;
    static const int User3 = 72;
    static const int User4 = 73;
    static const int User5 = 74;
    static const int User6 = 75;
    static const int User7 = 76;
    static const int User8 = 77;
    static const int User9 = 78;
    static constexpr int Mechanical1 = 80;
    static constexpr int Mechanical2 = 81;
    static constexpr int Mechanical3 = 82;
    static constexpr int Mechanical4 = 83;
    static bool isMechanicalLayerId(int id) { return id >= Mechanical1 && id <= Mechanical4; }

    // Layer colors (default scheme)
    static QColor copperTopColor() { return QColor(220, 40, 40); }      // Professional Red
    static QColor copperBottomColor() { return QColor(59, 130, 246); }  // Tech Blue
    static QColor silkscreenColor() { return QColor(240, 240, 240); }   // Clean Silkscreen White
    static QColor soldermaskColor() { return QColor(20, 100, 40, 140); }// Translucent Green
    static QColor edgeCutsColor() { return QColor(255, 200, 0); }       // High-viz Amber/Yellow
    static QColor drillColor() { return QColor(120, 120, 130); }        // Neutral Drill Grey

    // Theme synchronization & active-layer contrast dimming
    void syncColorsFromTheme(const PCBTheme* theme);
    bool dimInactiveLayers() const { return m_dimInactiveLayers; }
    void setDimInactiveLayers(bool dim);
    double inactiveLayerOpacity() const { return m_inactiveLayerOpacity; }
    void setInactiveLayerOpacity(double opacity) { m_inactiveLayerOpacity = qBound(0.08, opacity, 1.0); }
    double effectiveLayerOpacity(int layerId) const;

    // Stackup structures
    struct StackupLayer {
        int layerId;
        QString name;
        QString type; // "Copper", "Dielectric", "Core", "Prepreg"
        double thickness; // mm
        double dielectricConstant; // Er
        QString material;
        double copperWeightOz; // Valid for copper layers
    };

    struct BoardStackup {
        QList<StackupLayer> stack;
        double finishThickness; // Total mm
        QString surfaceFinish;  // ENIG, HASL, OSP...
        double solderMaskExpansion; // Board-wide default (mm)
        double pasteExpansion;      // Board-wide default (mm)
    };

    BoardStackup stackup() const { return m_stackup; }
    void setStackup(const BoardStackup& stackup);
    void updateStackupFromLayerCount(int count);

    QJsonObject toJson() const;
    void fromJson(const QJsonObject& json);

signals:
    void activeLayerChanged(int layerId);
    void layerVisibilityChanged(int layerId, bool visible);
    void layerLockedChanged(int layerId, bool locked);
    void layerListChanged();

private:
    PCBLayerManager();
    void initializeStandardLayers();

    QList<PCBLayer> m_layers;
    int m_activeLayerId;
    int m_copperLayerCount;  // 2 for 2-layer, 4 for 4-layer, etc.
    bool m_dimInactiveLayers = false;
    double m_inactiveLayerOpacity = 0.28;
    BoardStackup m_stackup;
};

#endif // PCBLAYER_H
