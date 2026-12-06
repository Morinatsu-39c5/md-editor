// PencilMenu.swift — Apple Pencil Pro: squeeze opens a fan of format buttons
// (bold, italic, strikethrough, highlight, code, link) above the pencil tip,
// on the side away from the hand: upper left for the right hand, upper right
// for the left (chosen in Preferences, or told from the barrel's lean).
//
// While it is open, rolling the pencil scrolls the pane under it, hovering or
// with the tip held on the screen (which then does not edit); the fan shrinks
// to an icon on the hand's side, level with the tip when scrolling began.
// A tap on the icon brings the fan back. Roll does
// nothing while the menu is closed. The pencil gives a haptic tick every so
// far scrolled; iPadOS plays pencil haptics only while the tip is down, so
// the ticks are felt when rolling with the tip held on the screen. Speed,
// direction, smoothing, haptics and handedness are in Preferences.
import SwiftUI
import UIKit

@MainActor
@Observable
final class PencilMenu {
    enum State { case hidden, full, mini }

    private(set) var state = State.hidden
    /// Where the pencil was when it opened, in window coordinates.
    private(set) var anchor: CGPoint?
    /// The hand holding the pencil when it opened.
    private(set) var rightHanded = true
    /// Where the pencil entered scroll mode, in window coordinates.
    private(set) var rollPoint: CGPoint?
    /// The last hand told from the barrel's lean (Handedness.auto).
    private var leanRight = true

    var interfaceRightHanded: Bool {
        switch Handedness(rawValue: AppSettings.shared.pencil.hand) ?? .auto {
        case .auto: state == .hidden ? leanRight : rightHanded
        case .right: true
        case .left: false
        }
    }

    /// Scrolls by a distance (points, down is positive) at a window point,
    /// and returns how far the pane really moved.
    @ObservationIgnored var scroll: ((CGFloat, CGPoint) -> CGFloat)?
    @ObservationIgnored private var roll = RollTracker()
    @ObservationIgnored private var ticks = TickCounter()
    /// The tip is held on the screen, and whether it has scrolled since it went down.
    @ObservationIgnored private var contact = false
    @ObservationIgnored private var contactScrolled = false
    /// The buttons' centres and radii in window coordinates, set by PencilMenuView:
    /// a pencil touch there is a tap on the button, not a roll.
    @ObservationIgnored private var hotSpots: [(center: CGPoint, radius: CGFloat)] = []

    /// A fresh tracker with the current Preferences.
    private static func tracker() -> RollTracker {
        let p = AppSettings.shared.pencil
        return RollTracker(smoothing: p.smoothing, speed: p.speed, reversed: p.reversed)
    }

    /// Squeeze: opens the menu by the pencil, or closes it.
    func squeezed(at point: CGPoint?, azimuth: Double?) {
        if state != .hidden {
            close()
            return
        }
        if let azimuth { leaned(azimuth) }
        rightHanded = interfaceRightHanded
        anchor = point
        roll = Self.tracker()
        ticks.reset()
        state = .full
    }

    /// A roll sample from the pencil, hovering or held on the screen (radians).
    func rolled(_ angle: Double, at point: CGPoint, tick: (() -> Void)? = nil) {
        guard state != .hidden else { return }
        let dy = roll.update(angle)
        guard dy != 0 else { return }
        if state == .full {
            rollPoint = point
            state = .mini
        }
        if contact { contactScrolled = true }
        let moved = scroll?(CGFloat(dy), point) ?? 0
        if ticks.add(Double(moved)) > 0, AppSettings.shared.pencil.haptics { tick?() }
    }

    /// Out of hover range, or the tip went down or up: the next angle starts afresh.
    func hoverEnded() { roll.lift() }

    // MARK: the tip held on the screen

    func setHotSpots(_ spots: [(center: CGPoint, radius: CGFloat)]) { hotSpots = spots }

    /// A pencil touch at `point` (window coordinates) is ours: the menu is open
    /// and it is not on one of its buttons.
    func takesContact(at point: CGPoint) -> Bool {
        state != .hidden && !hotSpots.contains { hypot($0.center.x - point.x, $0.center.y - point.y) <= $0.radius }
    }

    func contactBegan() {
        roll.lift()
        contact = true
        contactScrolled = false
    }

    /// The tip came up: without a roll it was a tap outside the menu, which closes it.
    func contactEnded() {
        roll.lift()
        let tapped = contact && !contactScrolled
        contact = false
        if tapped && state == .full { close() }
    }

    func contactCancelled() {
        roll.lift()
        contact = false
    }

    /// The barrel's direction while hovering (radians, 0 = right).
    func leaned(_ azimuth: Double) {
        let next = Handedness.guess(azimuth: azimuth, previous: leanRight)
        if next != leanRight { leanRight = next }
    }

    /// The icon was tapped: the palette again, and the roll starts afresh
    /// (so the pencil's wobble does not shrink it straight back).
    func restore() {
        roll = Self.tracker()
        ticks.reset()
        state = .full
    }

    func close() {
        roll.reset()
        contact = false
        hotSpots = []
        state = .hidden
    }
}

// MARK: - pencil input

/// Attach Pencil input to the current document rather than an ancestor that
/// may belong to the browser, a presentation host, or another document.
struct PencilInput: ViewModifier {
    let menu: PencilMenu
    let enabled: Bool
    @Environment(\.preferredPencilSqueezeAction) private var preferredAction
    @State private var frame = CGRect.zero

    func body(content: Content) -> some View {
        content
            .onGeometryChange(for: CGRect.self) { $0.frame(in: .global) } action: { frame = $0 }
            .onPencilSqueeze { phase in
                guard enabled, AppSettings.shared.pencil.menu, preferredAction != .ignore,
                      case .ended(let value) = phase else { return }
                let point = value.hoverPose.map {
                    CGPoint(x: frame.minX + frame.width * $0.anchor.x, y: frame.minY + frame.height * $0.anchor.y)
                }
                menu.squeezed(at: point, azimuth: value.hoverPose?.azimuth.radians)
            }
            .gesture(PencilHoverInput(menu: menu, enabled: enabled))
            .gesture(PencilContactInput(menu: menu, enabled: enabled))
    }
}

private struct PencilHoverInput: UIGestureRecognizerRepresentable {
    let menu: PencilMenu
    let enabled: Bool

    func makeUIGestureRecognizer(context: Context) -> UIHoverGestureRecognizer {
        let recognizer = UIHoverGestureRecognizer()
        recognizer.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.pencil.rawValue)]
        return recognizer
    }

    func updateUIGestureRecognizer(_ recognizer: UIHoverGestureRecognizer, context: Context) {
        recognizer.isEnabled = enabled
    }

    func handleUIGestureRecognizerAction(_ recognizer: UIHoverGestureRecognizer, context: Context) {
        switch recognizer.state {
        case .began, .changed:
            menu.leaned(Double(recognizer.azimuthAngle(in: nil)))
            menu.rolled(Double(recognizer.rollAngle), at: recognizer.location(in: nil))
        default:
            menu.hoverEnded()
        }
    }
}

private struct PencilContactInput: UIGestureRecognizerRepresentable {
    let menu: PencilMenu
    let enabled: Bool

    func makeCoordinator(converter: CoordinateSpaceConverter) -> Coordinator { Coordinator(menu: menu) }

    func makeUIGestureRecognizer(context: Context) -> PencilContactGesture {
        let recognizer = PencilContactGesture()
        recognizer.delegate = context.coordinator
        return recognizer
    }

    func updateUIGestureRecognizer(_ recognizer: PencilContactGesture, context: Context) {
        recognizer.isEnabled = enabled
    }

    func handleUIGestureRecognizerAction(_ recognizer: PencilContactGesture, context: Context) {
        switch recognizer.state {
        case .began:
            menu.contactBegan()
            context.coordinator.prepareFeedback(in: recognizer.view)
            fallthrough
        case .changed:
            let point = recognizer.location(in: nil)
            menu.rolled(recognizer.roll, at: point) { context.coordinator.tick(at: point) }
        case .ended:
            menu.contactEnded()
        default:
            menu.contactCancelled()
        }
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        let menu: PencilMenu
        private var feedback: UICanvasFeedbackGenerator?
        private weak var feedbackView: UIView?

        init(menu: PencilMenu) { self.menu = menu }

        func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
            menu.takesContact(at: touch.location(in: nil))
        }

        func prepareFeedback(in view: UIView?) {
            guard let view else { return }
            if view !== feedbackView {
                feedback = UICanvasFeedbackGenerator(view: view)
                feedbackView = view
            }
            feedback?.prepare()
        }

        func tick(at point: CGPoint) {
            if let view = feedbackView { feedback?.alignmentOccurred(at: view.convert(point, from: nil)) }
        }
    }
}

/// The pencil tip held on the screen: recognised as soon as it is down (so
/// nothing under it starts selecting or writing), with its barrel roll.
final class PencilContactGesture: UIGestureRecognizer {
    /// The roll angle of the last sample (radians).
    private(set) var roll = 0.0
    private weak var touch: UITouch?

    override init(target: Any?, action: Selector?) {
        super.init(target: target, action: action)
        allowedTouchTypes = [NSNumber(value: UITouch.TouchType.pencil.rawValue)]
        cancelsTouchesInView = true
        delaysTouchesBegan = false
    }

    private func sample(_ t: UITouch) {
        if #available(iOS 17.5, *) { roll = Double(t.rollAngle) }
    }

    override func location(in view: UIView?) -> CGPoint {
        touch?.location(in: view) ?? super.location(in: view)
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        guard touch == nil, let t = touches.first, t.type == .pencil else {
            touches.forEach { ignore($0, for: event) }
            return
        }
        touch = t
        sample(t)
        state = .began
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent) {
        guard let t = touch, touches.contains(t) else { return }
        sample(t)
        state = .changed
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) {
        guard let t = touch, touches.contains(t) else { return }
        state = .ended
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) {
        guard let t = touch, touches.contains(t) else { return }
        state = .cancelled
    }

    override func reset() {
        super.reset()
        touch = nil
    }
}

// MARK: - the fan

struct PencilMenuView: View {
    let menu: PencilMenu
    let sync: SyncController
    /// Formatting needs the editor (not in reading mode); scrolling works anyway.
    var canEdit: Bool

    private static let actions: [FormatAction] = [.bold, .italic, .strike, .mark, .code, .link]
    /// Button centres lie on this arc around the tip, clear of the pencil itself.
    private static let radius: CGFloat = 118
    private static let button: CGFloat = 40
    private static let band: CGFloat = 56
    /// The arc for the left hand, in degrees on screen (0 = right, -90 = up):
    /// the upper right. The right hand's is its mirror image, the upper left.
    private static let first = -95.0, last = 5.0
    private static let mini: CGFloat = 44

    var body: some View {
        GeometryReader { geo in
            let frame = geo.frame(in: .global)
            let miniCenter = miniCenter(in: frame)
            let fan = Fan(tip: tip(geo), area: geo.size, rightHanded: menu.rightHanded)
            let _ = menu.setHotSpots(hotSpots(fan, miniCenter: miniCenter, origin: frame.origin))
            ZStack(alignment: .topLeading) {
                if menu.state == .full {
                    // a tap anywhere else closes it
                    Color.clear
                        .contentShape(Rectangle())
                        .onTapGesture { menu.close() }
                }
                switch menu.state {
                case .hidden:
                    EmptyView()
                case .full:
                    buttons(fan)
                        .transition(.scale(scale: 0.3, anchor: fan.unitTip).combined(with: .opacity))
                case .mini:
                    icon
                        .position(miniCenter)
                        .transition(miniTransition(safeArea: geo.safeAreaInsets))
                }
            }
        }
        .animation(.snappy(duration: 0.22), value: menu.state)
    }

    /// Where a pencil touch is a tap on the menu rather than a roll (window coordinates).
    private func hotSpots(_ fan: Fan, miniCenter: CGPoint, origin: CGPoint) -> [(center: CGPoint, radius: CGFloat)] {
        func global(_ p: CGPoint) -> CGPoint { CGPoint(x: p.x + origin.x, y: p.y + origin.y) }
        switch menu.state {
        case .hidden: return []
        case .full: return fan.angles.map { (global(fan.point($0)), Self.band / 2 + 4) }
        case .mini: return [(global(miniCenter), Self.mini / 2 + 6)]
        }
    }

    private func miniCenter(in frame: CGRect) -> CGPoint {
        let inset = Self.mini / 2 + 6
        let xInset = min(inset, frame.width / 2)
        let yInset = min(inset, frame.height / 2)
        let y = (menu.rollPoint?.y ?? frame.midY) - frame.minY
        return CGPoint(x: menu.rightHanded ? frame.width - xInset : xInset,
                       y: min(max(y, yInset), frame.height - yInset))
    }

    private func miniTransition(safeArea: EdgeInsets) -> AnyTransition {
        let clearance = Self.mini + max(safeArea.leading, safeArea.trailing) + 8
        let outward = menu.rightHanded ? clearance : -clearance
        return .asymmetric(insertion: .scale(scale: 0.7).combined(with: .opacity),
                           removal: .offset(x: outward).combined(with: .opacity).animation(.easeOut(duration: 0.2)))
    }

    /// The pencil tip in this view; without a hover position, the middle.
    private func tip(_ geo: GeometryProxy) -> CGPoint {
        let origin = geo.frame(in: .global).origin
        guard let a = menu.anchor else { return CGPoint(x: geo.size.width / 2, y: geo.size.height / 2) }
        return CGPoint(x: a.x - origin.x, y: a.y - origin.y)
    }

    /// Where the buttons go: above the tip on the side away from the hand,
    /// mirrored to the other side or downwards when there is no room.
    private struct Fan {
        /// The arc's centre: the tip, moved in if the fan would leave the window.
        private(set) var tip: CGPoint
        let angles: [Double]
        let unitTip: UnitPoint

        init(tip: CGPoint, area: CGSize, rightHanded: Bool) {
            self.tip = tip
            let reach = PencilMenuView.radius + PencilMenuView.band / 2 + 8
            let left = rightHanded
                ? tip.x - reach >= 0 || tip.x + reach > area.width // the upper left, unless there is no room
                : tip.x + reach > area.width && tip.x - reach >= 0
            let down = tip.y - reach < 0
            let n = PencilMenuView.actions.count
            angles = (0..<n).map { i in
                var a = PencilMenuView.first + (PencilMenuView.last - PencilMenuView.first) * Double(i) / Double(n - 1)
                if left { a = 180 - a }
                if down { a = -a }
                return a
            }
            // keep the whole band on screen
            let pad = PencilMenuView.band / 2 + 8
            let pts = angles.map { a -> CGPoint in
                let r = CGFloat(a * .pi / 180)
                return CGPoint(x: tip.x + PencilMenuView.radius * cos(r), y: tip.y + PencilMenuView.radius * sin(r))
            }
            let minX = pts.map(\.x).min()! - pad, maxX = pts.map(\.x).max()! + pad
            let minY = pts.map(\.y).min()! - pad, maxY = pts.map(\.y).max()! + pad
            self.tip.x += max(0, -minX) - max(0, maxX - area.width)
            self.tip.y += max(0, -minY) - max(0, maxY - area.height)
            unitTip = UnitPoint(x: area.width > 0 ? tip.x / area.width : 0.5,
                                y: area.height > 0 ? tip.y / area.height : 0.5)
        }

        func point(_ degrees: Double, radius: CGFloat = PencilMenuView.radius) -> CGPoint {
            let r = CGFloat(degrees * .pi / 180)
            return CGPoint(x: tip.x + radius * cos(r), y: tip.y + radius * sin(r))
        }

        /// The band behind the buttons: the arc, widened, with round ends.
        var band: Path {
            let a0 = angles[0], a1 = angles[angles.count - 1]
            let pts = (0...32).map { point(a0 + (a1 - a0) * Double($0) / 32) }
            return Path { $0.addLines(pts) }
                .strokedPath(StrokeStyle(lineWidth: PencilMenuView.band, lineCap: .round, lineJoin: .round))
        }
    }

    private func buttons(_ fan: Fan) -> some View {
        ZStack(alignment: .topLeading) {
            fan.band.fill(.thickMaterial)
                .shadow(color: .black.opacity(0.18), radius: 12, y: 4)
            fan.band.stroke(Color(uiColor: .separator).opacity(0.5), lineWidth: 0.5)
            ForEach(Array(Self.actions.enumerated()), id: \.offset) { i, a in
                item(a).position(fan.point(fan.angles[i]))
            }
        }
        .disabled(!canEdit)
    }

    private func item(_ a: FormatAction) -> some View {
        let on = a.inlineKind.map { sync.activeFormats.contains($0) } ?? false
        return Button {
            a.perform(sync)
        } label: {
            Image(systemName: Self.symbol(a))
                .font(.system(size: 17, weight: .medium))
                .frame(width: Self.button, height: Self.button)
                .background(on ? Color.accentColor.opacity(0.18) : .clear, in: Circle())
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(on ? Color.accentColor : .primary)
        .accessibilityLabel(a.title)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    private var icon: some View {
        Button {
            menu.restore()
        } label: {
            Image(systemName: "bold.italic.underline")
                .font(.system(size: 16, weight: .medium))
                .frame(width: Self.mini, height: Self.mini)
                .background(.regularMaterial, in: Circle())
                .overlay(Circle().strokeBorder(Color(uiColor: .separator).opacity(0.5), lineWidth: 0.5))
                .shadow(color: .black.opacity(0.18), radius: 8, y: 3)
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(L("格式"))
    }

    private static func symbol(_ a: FormatAction) -> String {
        switch a {
        case .bold: "bold"
        case .italic: "italic"
        case .strike: "strikethrough"
        case .mark: "highlighter"
        case .code: "chevron.left.forwardslash.chevron.right"
        default: "link"
        }
    }
}
