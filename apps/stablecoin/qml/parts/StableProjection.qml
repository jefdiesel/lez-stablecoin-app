import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "StableText.js" as T

// The ratio over a horizon the user picks, if both rates stay as they are.
StableCard {
    id: root

    property string ownerId: ""
    property var backend: null
    property var runtime: null
    property var projection: null
    property string error: ""
    property int request: 0
    // Changes when the position does, or anything in the protocol the ratio depends on.
    property string revision: ""

    readonly property var horizons: [
        { text: qsTr("7 days"), value: "604800000" },
        { text: qsTr("30 days"), value: "2592000000" },
        { text: qsTr("90 days"), value: "7776000000" },
        { text: qsTr("1 year"), value: "31536000000" },
        { text: qsTr("5 years"), value: "157680000000" }
    ]

    title: qsTr("If nothing changes")

    function load() {
        if (!root.backend || !root.runtime || root.ownerId === "")
            return
        const serial = ++root.request
        root.runtime.watch(root.backend.projectPosition(root.ownerId, root.horizons[horizon.currentIndex].value), function(result) {
            if (serial !== root.request)
                return
            root.error = result.status === "ok" ? "" : T.explain(result.error)
            root.projection = result.status === "ok" ? result.projection : null
            chart.requestPaint()
        }, function(error) {
            if (serial === root.request)
                root.error = String(error)
        })
    }

    onOwnerIdChanged: load()
    onRevisionChanged: load()
    Component.onCompleted: load()

    LogosFormField {
        Layout.fillWidth: true
        label: qsTr("Look ahead")
        LogosComboBox {
            id: horizon
            objectName: "stableHorizon"
            model: root.horizons.map(function(h) { return h.text })
            currentIndex: 1
            onActivated: root.load()
        }
    }

    LogosText {
        Layout.fillWidth: true
        objectName: "stableTimeToMinimum"
        visible: root.projection !== null
        wrapMode: Text.WordWrap
        font.weight: Theme.typography.weightBold
        color: root.projection && root.projection.reachesMinimumWithinHorizon ? Theme.palette.warning : Theme.palette.text
        text: {
            const p = root.projection
            if (!p) return ""
            if (p.end.status === "no_debt") return qsTr("Without debt the ratio can't fall.")
            if (p.timeToMinimumMilliseconds === "0") return qsTr("This position is below the minimum now.")
            if (!p.timeToMinimumMilliseconds) return qsTr("It would not reach the minimum in the next %1.").arg(p.searchedText)
            return qsTr("It could reach the minimum in about %1, on %2.").arg(p.timeToMinimumText).arg(p.minimumReachedAt.text)
        }
    }

    Canvas {
        id: chart
        Layout.fillWidth: true
        implicitHeight: 140
        visible: root.projection !== null && root.projection.end.status !== "no_debt"
        Accessible.role: Accessible.Graphic
        Accessible.name: root.projection ? qsTr("Ratio over %1").arg(root.projection.horizonText) : ""

        onWidthChanged: requestPaint()

        // Pixels only: the ratios are read as numbers to place a line, not to report one.
        onPaint: {
            const c = getContext("2d")
            c.reset()
            const p = root.projection
            if (!p || !p.points || p.points.length === 0 || p.points[0].ratioPercent === undefined)
                return
            const ys = p.points.map(function(point) { return parseFloat(point.ratioPercent) })
            const floor = parseFloat(p.end.minimumRatioPercent)
            const top = Math.max(floor, Math.max.apply(null, ys))
            const bottom = Math.min(floor, Math.min.apply(null, ys))
            const pad = Math.max((top - bottom) * 0.15, 1)
            const y = function(v) { return height - (v - bottom + pad) / (top - bottom + 2 * pad) * height }
            c.lineWidth = 1
            c.strokeStyle = Theme.palette.error
            c.beginPath()
            for (let x = 0; x < width; x += 10) {
                c.moveTo(x, y(floor))
                c.lineTo(Math.min(x + 5, width), y(floor))
            }
            c.stroke()
            c.lineWidth = 2
            c.strokeStyle = Theme.palette.text
            c.beginPath()
            for (let i = 0; i < ys.length; ++i) {
                const x = i / (ys.length - 1) * width
                if (i === 0) c.moveTo(x, y(ys[i]))
                else c.lineTo(x, y(ys[i]))
            }
            c.stroke()
        }
    }

    StableValue {
        visible: chart.visible
        copyColumn: false
        label: qsTr("Ratio now")
        value: root.projection && chart.visible ? T.percent(root.projection.points[0].ratioPercent) : ""
    }
    StableValue {
        visible: chart.visible
        copyColumn: false
        label: root.projection ? qsTr("Ratio in %1").arg(root.projection.horizonText) : ""
        value: root.projection ? T.percent(root.projection.end.ratioPercent) : ""
        strong: true
    }
    StableValue {
        visible: chart.visible
        copyColumn: false
        label: qsTr("Minimum (dashed line)")
        value: root.projection ? T.percent(root.projection.end.minimumRatioPercent) : ""
    }

    LogosNotice {
        Layout.fillWidth: true
        shown: root.error !== ""
        severity: LogosNotice.Error
        message: root.error
    }

    LogosText {
        Layout.fillWidth: true
        objectName: "stableProjectionAssumption"
        wrapMode: Text.WordWrap
        color: Theme.palette.textTertiary
        font.pixelSize: Theme.typography.secondaryText
        text: (root.projection && root.projection.snapshot ? qsTr("Calculated for %1.").arg(root.projection.snapshot.text) + " " : "")
            + qsTr("Assumes the minimum, the stability fee and the redemption rate stay as they are. The redemption price needs a working price feed to go on moving after a week. A rising price is counted as rising all the time, a falling one as stopping after that week, whichever is worse for you. Rates do change, so treat this as a guide.")
    }
}
