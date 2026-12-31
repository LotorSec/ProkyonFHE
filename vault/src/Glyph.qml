import QtQuick
import QtQuick.Shapes

// All icons use the same 24-unit grid, including on the software renderer.
Item {
    id: glyph
    required property string name
    property color ink: "black"
    property int pixels: 19
    property real weight: 1.75
    implicitHeight: pixels
    implicitWidth: pixels
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    function outline(key: string): string {
        switch (key) {
        case "shield": return "M12 2 L21 5 V11 Q21 18 12 22 Q3 18 3 11 V5 Z M8 12 L11 15 L16 9"
        case "share": return "M12 14 V2 M8 6 L12 2 L16 6 M6 9 H4 V21 H20 V9 H18"
        case "search": return "M17 10.5 A6.5 6.5 0 1 1 4 10.5 A6.5 6.5 0 1 1 17 10.5 M15 15 L21 21"
        case "drive": return "M3 13 L5.5 5.5 Q5.9 4.5 7 4.5 H17 Q18.1 4.5 18.5 5.5 L21 13 M5 12 H19 Q21 12 21 14 V17.5 Q21 19.5 19 19.5 H5 Q3 19.5 3 17.5 V14 Q3 12 5 12 Z M6.5 15.8 H7 M10 15.8 H10.5"
        case "compute": return "M7 5 H17 Q19 5 19 7 V17 Q19 19 17 19 H7 Q5 19 5 17 V7 Q5 5 7 5 Z M9 9 H15 V15 H9 Z M9 2 V5 M15 2 V5 M9 19 V22 M15 19 V22 M2 9 H5 M2 15 H5 M19 9 H22 M19 15 H22"
        case "key": return "M14 14 A6 6 0 1 0 10 10 L3 17 V21 H7 V18 H10 V16 Z M16 8 H16.1"
        case "pulse": return "M2 12 H6.5 L10 3.5 L14 20.5 L17.5 12 H22"
        case "terminal": return "M4.5 5.5 L11 12 L4.5 18.5 M12 18.5 H20"
        case "screen": return "M4 4 H20 Q22 4 22 6 V15 Q22 17 20 17 H4 Q2 17 2 15 V6 Q2 4 4 4 Z M12 17 V21 M8 21 H16"
        case "settings": return "M10 2 H14 L14.8 4.7 L17.1 6 L19.8 5.4 L21.8 8.8 L19.9 11 V13 L21.8 15.2 L19.8 18.6 L17.1 18 L14.8 19.3 L14 22 H10 L9.2 19.3 L6.9 18 L4.2 18.6 L2.2 15.2 L4.1 13 V11 L2.2 8.8 L4.2 5.4 L6.9 6 L9.2 4.7 Z M15.4 12 A3.4 3.4 0 1 1 8.6 12 A3.4 3.4 0 1 1 15.4 12 Z"
        case "help": return "M22 12 A10 10 0 1 1 2 12 A10 10 0 1 1 22 12 Z M9 9 A3.1 3.1 0 1 1 13.3 11.8 Q12 12.5 12 14 M12 17.2 V17.5"
        case "refresh": return "M20 10 A8.3 8.3 0 0 0 5.5 6.7 L3.3 9 M3.3 4.6 V9 H7.7 M4 14 A8.3 8.3 0 0 0 18.5 17.3 L20.7 15 M20.7 19.4 V15 H16.3"
        case "moon": return "M20.9 14.1 A9 9 0 0 1 9.9 3.1 A9.2 9.2 0 1 0 20.9 14.1 Z"
        case "sun": return "M16.5 12 A4.5 4.5 0 1 1 7.5 12 A4.5 4.5 0 1 1 16.5 12 Z M12 1.5 V4 M12 20 V22.5 M1.5 12 H4 M20 12 H22.5 M4.5 4.5 L6.3 6.3 M17.7 17.7 L19.5 19.5 M4.5 19.5 L6.3 17.7 M17.7 6.3 L19.5 4.5"
        case "sidebar": return "M4.5 3.5 H19.5 Q22 3.5 22 6 V18 Q22 20.5 19.5 20.5 H4.5 Q2 20.5 2 18 V6 Q2 3.5 4.5 3.5 Z M8 3.5 V20.5 M16.5 8.8 L13.2 12 L16.5 15.2"
        case "chevron": return "M9 5 L16 12 L9 19"
        case "sort": return "M7 9 L12 4 L17 9 M7 15 L12 20 L17 15"
        case "back": return "M20 12 H4 M11 5 L4 12 L11 19"
        case "close": return "M6 6 L18 18 M18 6 L6 18"
        case "check": return "M4 12 L9 17 L20 6"
        case "plus": return "M5 12 H19 M12 5 V19"
        case "edit": return "M4 16 L16.5 3.5 Q18 2 19.5 3.5 L21 5 Q22 6.5 20.5 8 L8 20 L3 21 Z M14 6 L18 10"
        case "vault": return "M5 3 H19 Q21 3 21 5 V19 Q21 21 19 21 H5 Q3 21 3 19 V5 Q3 3 5 3 M15.5 12 A3.5 3.5 0 1 1 8.5 12 A3.5 3.5 0 1 1 15.5 12 M12 6 V8.5 M6 12 H8.5 M12 15.5 V18 M15.5 12 H18"
        case "pin": return "M8 3 H16 M9 3 V10 L5 14 H19 L15 10 V3 M12 14 V21"
        case "document": return "M6 3 H14 L20 9 V19 Q20 21 18 21 H6 Q4 21 4 19 V5 Q4 3 6 3 M14 3 V9 H20 M8 13 H16 M8 17 H13"
        case "spreadsheet": return "M4 4 H20 V20 H4 Z M4 9 H20 M4 14 H20 M10 9 V20"
        case "photo": return "M5 3 H19 Q21 3 21 5 V19 Q21 21 19 21 H5 Q3 21 3 19 V5 Q3 3 5 3 Z M3 17 L9 11 L14 16 L17 13 L21 17 M16 7 A1.5 1.5 0 1 0 16 10 A1.5 1.5 0 1 0 16 7"
        case "archive": return "M3 4 H21 V9 H3 Z M5 9 V20 H19 V9 M10 13 H14"
        case "audio": return "M3 10 V14 M7.5 6 V18 M12 3 V21 M16.5 7 V17 M21 10 V14"
        case "video": return "M3 5 H21 V19 H3 Z M10 9 L15 12 L10 15 Z"
        case "slides": return "M3 4 H21 M5 4 V16 H19 V4 M12 16 V21 M8 21 H16 M8 12 L11 9 L13 11 L16 8"
        case "code": return "M7 7 L2 12 L7 17 M17 7 L22 12 L17 17 M14 4 L10 20"
        case "pdf": return "M5 10 V3 H14 L19 8 V10 M14 3 V8 H19 M3 20 V13 H5 A2 2 0 0 1 5 17 H3 M10 20 V13 H11 Q14 13 14 16.5 Q14 20 11 20 Z M18 20 V13 H22 M18 16.5 H21"
        case "eye": return "M1.5 12 Q6 4.5 12 4.5 Q18 4.5 22.5 12 Q18 19.5 12 19.5 Q6 19.5 1.5 12 Z M15.3 12 A3.3 3.3 0 1 1 8.7 12 A3.3 3.3 0 1 1 15.3 12"
        case "eyeOff": return "M3 3 L21 21 M9.6 4.8 Q11 4.5 12 4.5 Q18 4.5 22.5 12 Q21 14.5 18.9 16 M15.3 19 Q13.7 19.5 12 19.5 Q6 19.5 1.5 12 Q3 9 5.6 7.1 M8.8 10.5 A3.5 3.5 0 0 0 13.5 15.2"
        case "lock": return "M6.5 10 H17.5 Q20 10 20 12.5 V19 Q20 21.5 17.5 21.5 H6.5 Q4 21.5 4 19 V12.5 Q4 10 6.5 10 Z M7 10 V7 A5 5 0 0 1 17 7 V10 M12 14.5 V17"
        case "unlock": return "M6.5 10 H17.5 Q20 10 20 12.5 V19 Q20 21.5 17.5 21.5 H6.5 Q4 21.5 4 19 V12.5 Q4 10 6.5 10 Z M7 10 V7 A5 5 0 0 1 16.7 5.5 M12 14.5 V17"
        case "clock": return "M22 12 A10 10 0 1 1 2 12 A10 10 0 1 1 22 12 Z M12 6.5 V12 L15.5 14.3"
        case "folder": return "M4 5 H9 L11.5 7.5 H20 Q22 7.5 22 9.5 V17 Q22 19 20 19 H4 Q2 19 2 17 V7 Q2 5 4 5 Z"
        case "play": return "M6 4 L20 12 L6 20 Z"
        case "power": return "M12 2 V11 M7 5 A9 9 0 1 0 17 5"
        default: return ""
        }
    }
    Shape {
        // Draw antialiased curves even without window-wide multisampling.
        // Qt before 6.6 and the software backend keep their native renderer.
        antialiasing: true
        Component.onCompleted: {
            if ("preferredRendererType" in this)
                this.preferredRendererType = Shape.CurveRenderer
        }
        width: 24; height: 24
        anchors.centerIn: parent
        scale: glyph.pixels / 24
        ShapePath {
            strokeColor: glyph.ink
            strokeWidth: glyph.weight
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: glyph.outline(glyph.name) }
        }
    }
}
