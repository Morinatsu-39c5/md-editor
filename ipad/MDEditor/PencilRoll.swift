// PencilRoll.swift — turns Apple Pencil Pro barrel-roll angles into scroll
// distances (Foundation only, so it is tested on the Mac with the edits).
import Foundation

struct RollTracker {
    /// Scroll distance for one radian of roll at speed 1× (a full turn is about four screens).
    static let pointsPerRadian = 500.0

    /// How much the pencil's own wobble is filtered out (Preferences → 消抖):
    /// off, low, medium, high.
    struct Smoothing {
        /// Share of each new sample in the filtered angle (1 = no filter).
        let follow: Double
        /// Changes of the filtered angle smaller than this are held back
        /// until they add up (so slow rolls still scroll, jitter does not).
        let deadBand: Double
        /// Roll since the menu opened before it counts as scrolling (and the menu shrinks).
        let start: Double

        static let levels = [
            Smoothing(follow: 1, deadBand: 0.002, start: 0.15),
            Smoothing(follow: 0.5, deadBand: 0.004, start: 0.18),
            Smoothing(follow: 0.3, deadBand: 0.006, start: 0.22),
            Smoothing(follow: 0.18, deadBand: 0.01, start: 0.28),
        ]

        static func level(_ i: Int) -> Smoothing { levels[min(max(i, 0), levels.count - 1)] }
    }

    let smoothing: Smoothing
    /// Points per radian, negative to scroll the other way.
    let scale: Double

    init(smoothing: Int = 0, speed: Double = 1, reversed: Bool = false) {
        self.smoothing = Smoothing.level(smoothing)
        scale = Self.pointsPerRadian * speed * (reversed ? -1 : 1)
    }

    private var lastRaw: Double?
    /// The roll since `reset`, unwrapped (it can pass ±π), raw and filtered.
    private var raw = 0.0
    private var filtered = 0.0
    /// The filtered angle that has been turned into scrolling so far.
    private var emitted = 0.0
    /// Past the start angle: from here on the roll scrolls.
    private(set) var rolling = false

    /// The pencil has left hover range: its next angle starts afresh
    /// (the jump to it is not a roll).
    mutating func lift() { lastRaw = nil }

    /// The menu has opened (or closed): forget everything.
    mutating func reset() {
        lastRaw = nil
        raw = 0
        filtered = 0
        emitted = 0
        rolling = false
    }

    /// A new hover sample's roll angle (radians, any range): the scroll
    /// distance in points it calls for, 0 while nothing is to scroll yet.
    mutating func update(_ angle: Double) -> Double {
        defer { lastRaw = angle }
        guard let lastRaw else { return 0 }
        raw += Self.wrapped(angle - lastRaw)
        filtered += (raw - filtered) * smoothing.follow
        if !rolling {
            // the roll that starts it counts in full
            guard abs(filtered) >= smoothing.start else { return 0 }
            rolling = true
        }
        let d = filtered - emitted
        guard abs(d) >= smoothing.deadBand else { return 0 }
        emitted = filtered
        return d * scale
    }

    /// `d` brought into -π...π: a turn across the ±π seam is a small step,
    /// not almost a full turn the other way.
    static func wrapped(_ d: Double) -> Double {
        var d = d.truncatingRemainder(dividingBy: 2 * .pi)
        if d > .pi { d -= 2 * .pi }
        if d < -.pi { d += 2 * .pi }
        return d
    }
}

/// Which hand holds the pencil, from the direction its barrel leans
/// (the hover azimuth: 0 points right, y grows downwards). A right hand's
/// barrel leans to the right of the tip, a left hand's to the left.
enum Handedness: Int {
    case auto, right, left

    /// Below this the pencil is held too upright (or straight back) to tell.
    static let threshold = 0.25

    /// The hand for an azimuth (radians); an unclear one keeps `previous`.
    static func guess(azimuth: Double, previous: Bool) -> Bool {
        let x = cos(azimuth)
        if x > threshold { return true }
        if x < -threshold { return false }
        return previous
    }
}

/// A haptic tick for every `step` points scrolled, either way (like the
/// detents of a dial): scrolling that goes nowhere, at either end, ticks not.
struct TickCounter {
    /// Points of scrolling between two ticks.
    static let step = 90.0

    private var travelled = 0.0

    mutating func reset() { travelled = 0 }

    /// Points actually scrolled: how many ticks are due (usually 0 or 1).
    mutating func add(_ d: Double) -> Int {
        travelled += abs(d)
        let n = Int(travelled / Self.step)
        travelled -= Double(n) * Self.step
        return n
    }
}
