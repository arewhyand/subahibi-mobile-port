import GameController
import MetalKit
import UIKit

/// The game screen: an MTKView showing the engine's picture, and every kind
/// of input turned into the mouse and keyboard the game expects.
///
///   touch (iPhone, iPad, Vision Pro gaze + pinch)
///     tap                 left click
///     two-finger tap      right click (the game's menu / hides the text window)
///     swipe down / up     mouse wheel back / forward (the backlog)
///     press and hold      skip while held, if enabled
///     swipe left/right    next passage or backlog, if assigned
///   mouse or trackpad     move, left / right click and scroll as on a PC
///   keyboard              Return, Space, Escape, arrows, Ctrl, Page Up / Down ...
///   Apple TV remote       the touch surface moves a pointer, click = left click,
///                         Back = right click, up / down = wheel, Play/Pause = hold to skip
///   game controller       physical input goes to the shared mobile router on iOS.
///                         Other Apple hosts keep the virtual pointer.
final class GameViewController: UIViewController, UIGestureRecognizerDelegate {
    var pollSaveTransfers: ((GameViewController) -> Void)?
    private var renderer: Renderer!
    private var mtkView: MTKView { view as! MTKView }

    /// The pointer of the remote / a controller, in game pixels.
    private var virtualCursor = CGPoint(x: 640, y: 480)
    private var stickVelocity = CGVector.zero
    private var cursorLink: CADisplayLink?
    private var wheelAccumulator: CGFloat = 0
    private var scrollingPicture = false
    private var scrollingConfig: UInt32 = 0
    private var holdingCtrl = false
    private var inputGeneration = 0
    #if os(iOS)
    private let updateNotice = UpdateNotice()
    private lazy var gamepadInput = MobileGamepadInput { [weak self] in
        guard let self, let window = self.viewIfLoaded?.window,
              window.windowScene?.activationState == .foregroundActive else { return false }
        return UIApplication.shared.applicationState == .active && self.presentedViewController == nil
    }
    private lazy var storyHaptics = MobileStoryHaptics { [weak self] in
        guard let self, let window = self.viewIfLoaded?.window else { return false }
        return window.windowScene?.activationState == .foregroundActive && self.presentedViewController == nil
    }
    private struct InputLayout: Equatable {
        let viewport: CGRect
        let orientation: UIInterfaceOrientation
        let chapter: UInt32
        let artwork: CGRect
        let panel: CGRect
    }

    private struct EditorTouchSequence {
        let layout: InputLayout
        let pinching: Bool
    }

    private var editorContacts: [UITouch] = []
    private var editorSequence: EditorTouchSequence?
    private let touchFeather = UIImageView()
    private weak var touchObserver: UITapGestureRecognizer?
    private weak var dockTouchGesture: UILongPressGestureRecognizer?
    private var featherTouchStart: TimeInterval?
    private var featherStart: CFTimeInterval?
    private var featherOrigin = CGPoint.zero
    private weak var tapGesture: UITapGestureRecognizer?
    private var tapStart: InputLayout?
    private var tapStartedOnBackdrop = false
    private var tapStartedOnPresentation = false
    private weak var holdGesture: UILongPressGestureRecognizer?
    private var readingHold: (layout: InputLayout, location: CGPoint)?
    private weak var dialogueSwipeGesture: UIPanGestureRecognizer?
    private var dialogueSwipeStart: (layout: InputLayout, point: CGPoint)?
    private enum DialogueSwipeAxis { case pending, horizontal, vertical }
    private var dialogueSwipeAxis = DialogueSwipeAxis.pending
    private weak var configGesture: UILongPressGestureRecognizer?
    private var configStart: InputLayout?
    private var appliedOrientation: Int32 = 0

    private var editorOwnsInput: Bool {
        PortraitPanel_IsHudEditor(renderer.readingChapter) != 0 || !editorContacts.isEmpty
    }

    private var inputLayout: InputLayout {
        let nativeBacklog = renderer.readingChapter == 0 && AppleHost_NativeBacklogActive() != 0
        return InputLayout(viewport: view.bounds, orientation: view.window?.windowScene?.interfaceOrientation ?? .unknown,
                           chapter: nativeBacklog ? UInt32(BACKLOG_NATIVE_POINTER_SERIAL) : renderer.readingChapter,
                           artwork: renderer.contentRect, panel: nativeBacklog ? renderer.contentRect : renderer.readingRect)
    }
    #endif

    override func loadView() {
        view = MTKView(frame: .zero)
    }

    override func viewDidLoad() {
        super.viewDidLoad()
        guard let renderer = Renderer(view: mtkView) else {
            fatalError("Metal is not available")
        }
        self.renderer = renderer
        mtkView.delegate = renderer
        #if !os(tvOS)
        mtkView.isMultipleTouchEnabled = true
        #endif
        #if os(iOS)
        touchFeather.isUserInteractionEnabled = false
        touchFeather.alpha = 0
        view.addSubview(touchFeather)
        #endif
        installGestures()
        #if os(iOS)
        gamepadInput.onUnavailableBack = { [weak self] in self?.updateNotice.closeFromController() }
        gamepadInput.start()
        storyHaptics.attach()
        #else
        installControllers()
        #endif
        NotificationCenter.default.addObserver(self, selector: #selector(cancelInput),
                                               name: UIApplication.willResignActiveNotification, object: nil)
        EngineBridge.presentMessageBox = { [weak self] text, caption, flags, answer in
            self?.presentMessageBox(text: text, caption: caption, flags: flags, answer: answer) ?? answer(-1)
        }
        #if os(tvOS)
        renderer.cursor = virtualCursor
        AppleHost_SetTouchInput(0)
        #endif
        let link = CADisplayLink(target: self, selector: #selector(stepCursor))
        link.add(to: .main, forMode: .common)
        cursorLink = link
    }

    deinit {
        cursorLink?.invalidate()
    }

    func stopCursorUpdates() {
        #if os(iOS)
        gamepadInput.stop()
        storyHaptics.detach()
        updateNotice.stop()
        #endif
        cursorLink?.invalidate()
        cursorLink = nil
        pollSaveTransfers = nil
    }

    #if os(iOS)
    override var prefersStatusBarHidden: Bool { true }
    override var prefersHomeIndicatorAutoHidden: Bool { true }
    override var preferredScreenEdgesDeferringSystemGestures: UIRectEdge { .all }

    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        gamepadInput.refreshAvailability()
    }

    override func present(_ viewControllerToPresent: UIViewController, animated flag: Bool,
                          completion: (() -> Void)? = nil) {
        gamepadInput.suspend()
        storyHaptics.cancel()
        super.present(viewControllerToPresent, animated: flag, completion: completion)
    }

    override var supportedInterfaceOrientations: UIInterfaceOrientationMask {
        switch AppleHost_Orientation() {
        case 1: return .landscape
        case 2: return .portrait
        default: return UIDevice.current.userInterfaceIdiom == .pad ? .all : .allButUpsideDown
        }
    }

    private func applyOrientationPreference() {
        let mode = AppleHost_Orientation()
        guard mode != appliedOrientation, let scene = view.window?.windowScene else { return }
        appliedOrientation = mode
        setNeedsUpdateOfSupportedInterfaceOrientations()
        if mode != 0 {
            scene.requestGeometryUpdate(.iOS(interfaceOrientations: supportedInterfaceOrientations))
        }
    }

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        if let sequence = editorSequence, sequence.layout != inputLayout {
            cancelEditorSequence()
        }
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
        guard !editorOwnsInput else { return false }
        if gestureRecognizer === touchObserver {
            gamepadInput.takeTouchOwnership(at: touch.timestamp)
            featherTouchStart = touch.timestamp
            return true
        }
        if gestureRecognizer === dockTouchGesture {
            return AppleHost_GameplayMenuActive() == 0 && renderer.dockSlot(at: touch.location(in: view)) >= 0
        }
        let layout = inputLayout
        let chapter = layout.chapter
        let usesPanelPointer = PortraitPanel_IsChapterMap(chapter) != 0 || PortraitPanel_IsRouteChoice(chapter) != 0 ||
            PortraitPanel_IsSettings(chapter) != 0 || PortraitPanel_IsLandscapeSettings(chapter) != 0 ||
            PortraitPanel_IsExtras(chapter) != 0 || PortraitPanel_IsCoverTitle(chapter) != 0 ||
            PortraitPanel_IsConfirmation(chapter) != 0 || PortraitPanel_IsSaveGrid(chapter) != 0 ||
            PortraitPanel_IsBacklog(chapter) != 0
        if gestureRecognizer === configGesture {
            return usesPanelPointer && layout.panel.contains(touch.location(in: view))
        }
        if usesPanelPointer { return false }
        let location = touch.location(in: view)
        if gestureRecognizer === holdGesture {
            return AppleHost_GameplayMenuActive() != 0 ||
                (readingGesturePoint(at: location) != nil)
        }
        if gestureRecognizer === dialogueSwipeGesture {
            dialogueSwipeStart = readingGesturePoint(at: location).map { (inputLayout, $0) }
        }
        if gestureRecognizer === tapGesture {
            tapStart = inputLayout
            tapStartedOnPresentation = AppleHost_StartupIntro() != 0 || renderer.movieShown
            tapStartedOnBackdrop = (inputLayout.orientation.isPortrait || AppleHost_ReadingWindowHidden() != 0) &&
                renderer.backdropAdvancePoint(at: location) != nil
        }
        return true
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer) -> Bool {
        gestureRecognizer === touchObserver || otherGestureRecognizer === touchObserver ||
            gestureRecognizer === dockTouchGesture || otherGestureRecognizer === dockTouchGesture
    }

    private func readingGesturePoint(at location: CGPoint) -> CGPoint? {
        guard renderer.readingChapter == 0, AppleHost_GameplayMenuActive() == 0 else { return nil }
        if let point = picturePoint(location) {
            return renderer.dockSlot(at: location) >= 0 ? nil : point
        }
        return renderer.backdropAdvancePoint(at: location)
    }

    @objc private func dockPointer(_ recognizer: UILongPressGestureRecognizer) {
        switch recognizer.state {
        case .began, .changed:
            let phase = recognizer.state == .began ? CONFIG_POINTER_DOWN : CONFIG_POINTER_MOVE
            let slot = AppleHost_GameplayMenuActive() == 0 ? renderer.dockSlot(at: recognizer.location(in: view)) : -1
            Reading_DockTouch(Int32(phase), slot)
        default:
            Reading_DockTouch(Int32(CONFIG_POINTER_CANCEL), -1)
        }
    }

    @objc private func featherTapped(_ recognizer: UITapGestureRecognizer) {
        guard !editorOwnsInput, let started = featherTouchStart,
              CACurrentMediaTime() - started < 0.5 else { return }
        featherTouchStart = nil
        showTouchFeather(at: recognizer.location(in: view))
    }

    private func showTouchFeather(at point: CGPoint) {
        guard AppleHost_StartupIntro() == 0, Reading_TouchFeatherEnabled() != 0 else { return }
        if touchFeather.image == nil {
            var pixels = [UInt32](repeating: 0, count: Int(TOUCH_FEATHER_MAX_PIXELS))
            var width: Int32 = 0, height: Int32 = 0
            let ready = pixels.withUnsafeMutableBufferPointer {
                TouchFeedback_Copy($0.baseAddress, Int32($0.count), &width, &height)
            }
            guard ready != 0 else { return }
            let data = pixels.withUnsafeBytes { Data($0.prefix(Int(width * height) * 4)) }
            guard let provider = CGDataProvider(data: data as CFData),
                  let image = CGImage(width: Int(width), height: Int(height), bitsPerComponent: 8,
                                      bitsPerPixel: 32, bytesPerRow: Int(width) * 4,
                                      space: CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: [.byteOrder32Little, CGBitmapInfo(rawValue: CGImageAlphaInfo.first.rawValue)],
                                      provider: provider, decode: nil, shouldInterpolate: true,
                                      intent: .defaultIntent) else { return }
            touchFeather.image = UIImage(cgImage: image)
        }
        guard let art = touchFeather.image else { return }
        let scale = CGFloat(TOUCH_FEATHER_SIZE) / max(art.size.width, art.size.height)
        let w = art.size.width * scale, h = art.size.height * scale
        featherOrigin = point
        touchFeather.bounds.size = CGSize(width: w, height: h)
        touchFeather.alpha = 0
        featherStart = CACurrentMediaTime()
    }

    private func updateTouchFeather() {
        guard let start = featherStart else { return }
        var pose = TouchFeatherPose_t()
        let elapsed = Int32((CACurrentMediaTime() - start) * 1000)
        guard TouchFeedback_Pose(elapsed, &pose) != 0 else {
            featherStart = nil
            touchFeather.alpha = 0
            return
        }
        touchFeather.center = CGPoint(x: featherOrigin.x,
                                     y: featherOrigin.y + CGFloat(pose.drop))
        touchFeather.transform = CGAffineTransform(rotationAngle: CGFloat(pose.degrees) * .pi / 180)
        touchFeather.alpha = CGFloat(pose.opacity)
    }

    #endif

    // MARK: - touch, pointer, scroll

    private func installGestures() {
        #if os(tvOS)
        let pan = UIPanGestureRecognizer(target: self, action: #selector(remotePan(_:)))
        pan.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.indirect.rawValue)]
        view.addGestureRecognizer(pan)
        #else
        let tap = UITapGestureRecognizer(target: self, action: #selector(tap(_:)))
        view.addGestureRecognizer(tap)

        let twoFinger = UITapGestureRecognizer(target: self, action: #selector(rightTap(_:)))
        twoFinger.numberOfTouchesRequired = 2
        view.addGestureRecognizer(twoFinger)
        tap.require(toFail: twoFinger)

        let hold = UILongPressGestureRecognizer(target: self, action: #selector(hold(_:)))
        hold.minimumPressDuration = 0.6
        view.addGestureRecognizer(hold)

        let swipe = UIPanGestureRecognizer(target: self, action: #selector(swipe(_:)))
        swipe.maximumNumberOfTouches = 1
        view.addGestureRecognizer(swipe)
        tap.require(toFail: swipe)

        #if os(iOS)
        // A mouse or a trackpad (iPad, Mac) is handled as a real mouse in the touches
        // methods below - press, drag, release, either button - so the gestures take
        // fingers and the pencil only.
        tapGesture = tap
        holdGesture = hold
        dialogueSwipeGesture = swipe
        let fingers = [UITouch.TouchType.direct, .pencil].map { NSNumber(value: $0.rawValue) }
        let observer = UITapGestureRecognizer(target: self, action: #selector(featherTapped(_:)))
        observer.allowedTouchTypes = fingers
        observer.delegate = self
        observer.cancelsTouchesInView = false
        touchObserver = observer
        view.addGestureRecognizer(observer)
        let more = UILongPressGestureRecognizer(target: self, action: #selector(dockPointer(_:)))
        more.minimumPressDuration = 0
        more.allowableMovement = .greatestFiniteMagnitude
        more.allowedTouchTypes = fingers
        more.delegate = self
        more.cancelsTouchesInView = false
        dockTouchGesture = more
        view.addGestureRecognizer(more)
        for r in [tap, twoFinger, hold, swipe] as [UIGestureRecognizer] {
            r.allowedTouchTypes = fingers
            r.delegate = self
        }
        let config = UILongPressGestureRecognizer(target: self, action: #selector(configPointer(_:)))
        config.minimumPressDuration = 0
        config.allowableMovement = .greatestFiniteMagnitude
        config.allowedTouchTypes = fingers + [NSNumber(value: UITouch.TouchType.indirectPointer.rawValue)]
        config.delegate = self
        configGesture = config
        view.addGestureRecognizer(config)
        // the wheel and two-finger trackpad scrolling: scroll events only, no touches
        let scroll = UIPanGestureRecognizer(target: self, action: #selector(swipe(_:)))
        scroll.allowedScrollTypesMask = .all
        scroll.allowedTouchTypes = []
        view.addGestureRecognizer(scroll)

        let hover = UIHoverGestureRecognizer(target: self, action: #selector(hover(_:)))
        view.addGestureRecognizer(hover)
        #endif
        #endif
    }

    private func picturePoint(_ viewPoint: CGPoint) -> CGPoint? {
        if PortraitPanel_IsHudEditor(renderer.readingChapter) != 0 ||
            PortraitPanel_IsSettings(renderer.readingChapter) != 0 ||
            PortraitPanel_IsActionMenu(renderer.readingChapter) != 0 ||
            PortraitPanel_IsConfirmation(renderer.readingChapter) != 0 ||
            PortraitPanel_IsRouteChoice(renderer.readingChapter) != 0 ||
            PortraitPanel_IsMusic(renderer.readingChapter) != 0 ||
            PortraitPanel_IsExtras(renderer.readingChapter) != 0 ||
            PortraitPanel_IsSave(renderer.readingChapter) != 0 { return nil }
        if renderer.readingRect.contains(viewPoint) {
            if renderer.readingChapter != 0 { return nil }
            let point = renderer.gamePoint(from: viewPoint)
            return point.x >= 0 ? point : nil
        }
        if AppleHost_GameplayMenuActive() != 0 {
            if renderer.readingRect.isEmpty, renderer.contentRect.contains(viewPoint) {
                return renderer.gamePoint(from: viewPoint)
            }
            return CGPoint(x: -1, y: -1)
        }
        guard renderer.contentRect.contains(viewPoint) else { return nil }
        return renderer.gamePoint(from: viewPoint)
    }

    private func tapChapter(at point: CGPoint) -> Bool {
        let rect = renderer.readingRect
        let serial = renderer.readingChapter
        guard serial != 0, rect.contains(point) else { return false }
        let x = Int32(min(65535, (point.x - rect.minX) * 65536 / rect.width))
        let y = Int32(min(65535, (point.y - rect.minY) * 65536 / rect.height))
        AppleHost_ChapterTap(serial, x, y)
        return true
    }

    /// A touch has no hover: the game's "pointer suppressed" check ("B0 06")
    /// follows the last input, a pointer being whatever sent hover events lately.
    private var lastHover = Date.distantPast

    private func noteTouchOrPointer() {
        AppleHost_SetTouchInput(Date().timeIntervalSince(lastHover) < 2 ? 0 : 1)
    }

    @objc private func tap(_ r: UITapGestureRecognizer) {
        guard r.state == .ended else { return }
        #if os(iOS)
        let started = tapStart
        tapStart = nil
        let startedOnPresentation = tapStartedOnPresentation
        tapStartedOnPresentation = false
        let startedOnBackdrop = tapStartedOnBackdrop
        tapStartedOnBackdrop = false
        guard !editorOwnsInput else { return }
        let current = inputLayout
        guard let start = started, start.viewport == current.viewport,
              start.orientation == current.orientation else { return }
        if start.chapter != 0 || current.chapter != 0 {
            guard start == current else { return }
        }
        #endif
        let location = r.location(in: view)
        if AppleHost_StartupIntro() != 0 || renderer.movieShown {
            AppleHost_PresentationTap(Int32(location.x), Int32(location.y))
            return
        }
        #if os(iOS)
        if startedOnPresentation { return }
        #endif
        if tapChapter(at: location) { return }
        var hit = picturePoint(location)
        #if os(iOS)
        if hit == nil, startedOnBackdrop, start == current, view.bounds.contains(location) {
            hit = renderer.backdropAdvancePoint(at: location)
        }
        #endif
        guard let point = hit else {
            #if os(iOS)
            if start == current, current.chapter == 0, view.bounds.contains(location) {
                AppleHost_ReadingGesture(Int32(READING_GALLERY_ADVANCE), 0, 0)
            }
            #endif
            return
        }
        renderer.cursor = nil
        virtualCursor = point
        AppleHost_SetTouchInput(1)
        if AppleHost_GameplayMenuActive() != 0 {
            AppleHost_ConfigPointer(0, Int32(CONFIG_POINTER_CLICK), Int32(point.x), Int32(point.y))
            return
        }
        if Reading_DockTapFeedback(renderer.dockSlot(at: location)) != 0 { return }
        if renderer.isDockMenu(location, gamePoint: point) {
            click(button: 1, at: CGPoint(x: renderer.gameSize.width / 2, y: renderer.gameSize.height / 2))
        } else {
            click(button: 0, at: point)
        }
    }

    @objc private func rightTap(_ r: UITapGestureRecognizer) {
        guard r.state == .ended else { return }
        #if os(iOS)
        guard !editorOwnsInput else { return }
        #endif
        let location = r.location(in: view)
        var hit = picturePoint(location)
        #if os(iOS)
        if hit == nil, view.bounds.contains(location) {
            hit = renderer.customHudMenuPoint ?? renderer.portraitDialoguePoint
        }
        #endif
        guard let point = hit else { return }
        click(button: 1, at: point)
    }

    @objc private func hold(_ r: UILongPressGestureRecognizer) {
        let finished = r.state == .ended || r.state == .cancelled || r.state == .failed
        #if os(iOS)
        if editorOwnsInput {
            releaseReadingHold()
            return
        }
        if let start = readingHold {
            let location = r.location(in: view)
            let dx = location.x - start.location.x, dy = location.y - start.location.y
            if finished || start.layout != inputLayout || dx * dx + dy * dy >= 64 {
                releaseReadingHold()
            }
            return
        }
        #endif
        if AppleHost_GameplayMenuActive() != 0 {
            let location = r.location(in: view)
            if r.state == .began || r.state == .changed, let point = picturePoint(location) {
                AppleHost_ConfigPointer(0, Int32(CONFIG_POINTER_HOVER), Int32(point.x), Int32(point.y))
                AppleHost_SetTouchInput(0)
                AppleHost_PointerMove(Int32(point.x), Int32(point.y))
            } else if finished {
                AppleHost_ConfigPointer(0, Int32(CONFIG_POINTER_UP), -1, -1)
                AppleHost_PointerMove(-1, -1)
            }
            return
        }
        #if os(iOS)
        if r.state == .began {
            let location = r.location(in: view)
            if let point = readingGesturePoint(at: location) {
                readingHold = (inputLayout, location)
                noteTouchOrPointer()
                AppleHost_ReadingGesture(3, Int32(point.x), Int32(point.y))
            }
        }
        #else
        switch r.state {
        case .began:
            if picturePoint(r.location(in: view)) != nil { setCtrl(true) }
        case .ended, .cancelled, .failed: setCtrl(false)
        default: break
        }
        #endif
    }

    #if os(iOS)
    private func releaseReadingHold() {
        guard readingHold != nil else { return }
        readingHold = nil
        AppleHost_ReadingGesture(4, 0, 0)
    }

    /// Keep one axis for the entire touch. The vertical path still emits wheel notches.
    private func routeDialogueSwipe(_ r: UIPanGestureRecognizer) -> Bool {
        guard let start = dialogueSwipeStart else { return false }
        if r.state == .began { dialogueSwipeAxis = .pending }
        let movement = r.translation(in: view)
        let x = abs(movement.x), y = abs(movement.y)
        if r.state == .ended || r.state == .cancelled || r.state == .failed {
            dialogueSwipeStart = nil
            if r.state == .ended, start.layout == inputLayout, dialogueSwipeAxis != .vertical,
               x >= 40, x > 1.5 * y {
                let action = Reading_SwipeAction(movement.x < 0 ? 1 : 2)
                if action != 0 {
                    noteTouchOrPointer()
                    AppleHost_ReadingGesture(action, Int32(start.point.x), Int32(start.point.y))
                }
            }
            return dialogueSwipeAxis != .vertical
        }
        if dialogueSwipeAxis == .pending {
            if x >= 8 && x > 1.5 * y {
                dialogueSwipeAxis = .horizontal
            } else if y >= 8 {
                dialogueSwipeAxis = .vertical
            }
        }
        return dialogueSwipeAxis != .vertical
    }
    #endif

    /// Vertical swipes and scrolls become wheel notches: 40 points per notch.
    @objc private func swipe(_ r: UIPanGestureRecognizer) {
        #if os(iOS)
        guard !editorOwnsInput else { return }
        #endif
        if r.state == .began {
            wheelAccumulator = 0
            scrollingPicture = picturePoint(r.location(in: view)) != nil
            let serial = renderer.readingChapter
            scrollingConfig = (PortraitPanel_IsSettings(serial) != 0 || PortraitPanel_IsExtras(serial) != 0) &&
                renderer.readingRect.contains(r.location(in: view))
                ? serial : 0
        }
        #if os(iOS)
        if r === dialogueSwipeGesture, routeDialogueSwipe(r) { return }
        #endif
        if scrollingConfig != 0 {
            guard scrollingConfig == renderer.readingChapter, renderer.readingRect.height > 0,
                  r.state == .began || r.state == .changed else { return }
            let dy = r.translation(in: view).y
            r.setTranslation(.zero, in: view)
            AppleHost_ConfigScroll(scrollingConfig, Int32(dy * 65536 / renderer.readingRect.height))
            return
        }
        guard scrollingPicture, r.state == .began || r.state == .changed else { return }
        let dy = r.translation(in: view).y
        r.setTranslation(.zero, in: view)
        wheelAccumulator += dy
        while abs(wheelAccumulator) >= 40 {
            let notch: Int32 = wheelAccumulator > 0 ? 120 : -120
            AppleHost_Wheel(notch)
            wheelAccumulator -= wheelAccumulator > 0 ? 40 : -40
        }
    }

    #if os(iOS)
    @objc private func configPointer(_ r: UILongPressGestureRecognizer) {
        if r.state == .began { configStart = inputLayout }
        guard let start = configStart else { return }
        guard start == inputLayout, start.panel.width > 0, start.panel.height > 0 else {
            AppleHost_ConfigPointer(start.chapter, 3, 0, 0)
            configStart = nil
            return
        }
        let phase: Int32
        switch r.state {
        case .began: phase = 0
        case .changed: phase = 1
        case .ended: phase = 2
        case .cancelled, .failed: phase = 3
        default: return
        }
        let location = r.location(in: view)
        let x = Int32((location.x - start.panel.minX) * 65536 / start.panel.width)
        let y = Int32((location.y - start.panel.minY) * 65536 / start.panel.height)
        AppleHost_ConfigPointer(start.chapter, phase, x, y)
        if phase >= 2 { configStart = nil }
    }

    @objc private func hover(_ r: UIHoverGestureRecognizer) {
        let layout = inputLayout
        if PortraitPanel_IsCoverTitle(layout.chapter) != 0 || PortraitPanel_IsConfirmation(layout.chapter) != 0 ||
            PortraitPanel_IsSaveGrid(layout.chapter) != 0 || PortraitPanel_IsBacklog(layout.chapter) != 0 ||
            PortraitPanel_IsExtras(layout.chapter) != 0 || PortraitPanel_IsChapterMap(layout.chapter) != 0 ||
            PortraitPanel_IsRouteChoice(layout.chapter) != 0,
           !layout.panel.isEmpty {
            let p = r.location(in: view)
            let outside = r.state == .ended || r.state == .cancelled
            let x = outside ? -1 : Int32((p.x - layout.panel.minX) * 65536 / layout.panel.width)
            let y = outside ? -1 : Int32((p.y - layout.panel.minY) * 65536 / layout.panel.height)
            AppleHost_ConfigPointer(layout.chapter, 4, x, y)
            return
        }
        guard let p = picturePoint(r.location(in: view)) else { return }
        lastHover = Date()
        if AppleHost_GameplayMenuActive() != 0 {
            AppleHost_ConfigPointer(0, Int32(CONFIG_POINTER_HOVER), Int32(p.x), Int32(p.y))
        }
        AppleHost_SetTouchInput(0)
        AppleHost_PointerMove(Int32(p.x), Int32(p.y))
    }
    #endif

    #if os(iOS)
    // MARK: - editor touch, including a second contact or a mouse drag

    private func beginEditorTouches(_ touches: Set<UITouch>, event: UIEvent?) {
        let previousCount = editorContacts.count
        editorContacts.append(contentsOf: touches.filter {
            $0.type == .direct || $0.type == .pencil ||
                ($0.type == .indirectPointer && event?.buttonMask.contains(.secondary) != true)
        })
        guard editorContacts.count > previousCount,
              previousCount == 0 || editorSequence?.pinching == false else { return }
        let layout = inputLayout
        if let sequence = editorSequence, sequence.layout != layout {
            cancelEditorSequence()
            return
        }
        guard !layout.panel.isEmpty else { return }
        if editorContacts.count == 1 {
            guard layout.panel.contains(editorContacts[0].location(in: view)) else { return }
            editorSequence = EditorTouchSequence(layout: layout, pinching: false)
        } else {
            // The first finger can begin a drag before the second arrives.
            // Cancel its pending button/drag before starting the resize.
            cancelEditorSequence()
            guard editorContacts.prefix(2).allSatisfy({ $0.type == .direct }) else { return }
            editorSequence = EditorTouchSequence(layout: layout, pinching: true)
        }
        updateEditorSequence(phase: Int32(CONFIG_POINTER_DOWN))
    }

    private func updateEditorSequence(phase: Int32) {
        guard let sequence = editorSequence else { return }
        guard sequence.layout == inputLayout else {
            cancelEditorSequence()
            return
        }
        let rect = sequence.layout.panel
        let first = editorContacts[0].location(in: view)
        if sequence.pinching {
            let second = editorContacts[1].location(in: view)
            let center = CGPoint(x: (first.x + second.x) / 2, y: (first.y + second.y) / 2)
            let span = max(1, Int32(hypot(second.x - first.x, second.y - first.y) * 65536 / rect.width))
            AppleHost_HudPinch(sequence.layout.chapter, phase,
                Int32((center.x - rect.minX) * 65536 / rect.width),
                Int32((center.y - rect.minY) * 65536 / rect.height), span)
        } else {
            AppleHost_ConfigPointer(sequence.layout.chapter, phase,
                Int32((first.x - rect.minX) * 65536 / rect.width),
                Int32((first.y - rect.minY) * 65536 / rect.height))
        }
    }

    private func cancelEditorSequence() {
        guard let sequence = editorSequence else { return }
        editorSequence = nil
        if sequence.pinching {
            AppleHost_HudPinch(sequence.layout.chapter, Int32(CONFIG_POINTER_CANCEL), 0, 0, 0)
        } else {
            AppleHost_ConfigPointer(sequence.layout.chapter, Int32(CONFIG_POINTER_CANCEL), 0, 0)
        }
    }

    private func finishEditorTouches(_ touches: Set<UITouch>, cancelled: Bool) {
        if let sequence = editorSequence,
           editorContacts.prefix(sequence.pinching ? 2 : 1).contains(where: { touches.contains($0) }) {
            if cancelled {
                cancelEditorSequence()
            } else {
                updateEditorSequence(phase: Int32(CONFIG_POINTER_UP))
                editorSequence = nil
            }
        }
        // A finger left on the screen after a pinch cannot start an action.
        editorContacts.removeAll { touches.contains($0) }
    }

    // MARK: - mouse and trackpad: real presses

    private var pointerButton: Int32?
    private var decisionPress: (point: CGPoint, layout: InputLayout, moved: Bool)?

    private func pointerTouch(_ touches: Set<UITouch>) -> UITouch? {
        touches.first { $0.type == .indirectPointer }
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let contact = touches.first {
            gamepadInput.takeTouchOwnership(at: contact.timestamp)
        }
        if editorOwnsInput {
            beginEditorTouches(touches, event: event)
            return
        }
        guard let t = pointerTouch(touches), pointerButton == nil else { return super.touchesBegan(touches, with: event) }
        var button: Int32 = event?.buttonMask.contains(.secondary) == true ? 1 : 0
        let location = t.location(in: view)
        if button == 1, picturePoint(location) == nil, let anchor = renderer.customHudMenuPoint {
            click(button: 1, at: anchor)
            return
        }
        if button == 0 && (PortraitPanel_IsConfirmation(renderer.readingChapter) != 0 ||
            PortraitPanel_IsRouteChoice(renderer.readingChapter) != 0) {
            decisionPress = renderer.readingRect.contains(location)
                ? (location, inputLayout, false) : nil
            return
        }
        if button == 0 && tapChapter(at: location) { return }
        guard let p = picturePoint(location) else { return }
        if button == 0 && renderer.isDockMenu(location, gamePoint: p) { button = 1 }
        lastHover = Date()
        renderer.cursor = nil
        AppleHost_SetTouchInput(0)
        AppleHost_PointerMove(Int32(p.x), Int32(p.y))
        AppleHost_PointerButton(button, 1, Int32(p.x), Int32(p.y))
        pointerButton = button
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        if editorOwnsInput {
            if let sequence = editorSequence,
               editorContacts.prefix(sequence.pinching ? 2 : 1).contains(where: { touches.contains($0) }) {
                updateEditorSequence(phase: Int32(CONFIG_POINTER_MOVE))
            }
            return
        }
        if let t = pointerTouch(touches), var press = decisionPress {
            let location = t.location(in: view)
            press.moved = press.moved || hypot(location.x - press.point.x, location.y - press.point.y) > 8
            decisionPress = press
            return
        }
        guard let t = pointerTouch(touches), pointerButton != nil else { return super.touchesMoved(touches, with: event) }
        let location = t.location(in: view)
        let p = renderer.readingChapter != 0 && renderer.readingRect.contains(location)
            ? CGPoint(x: -1, y: -1) : renderer.gamePoint(from: location)
        AppleHost_PointerMove(Int32(p.x), Int32(p.y))
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        if editorOwnsInput {
            finishEditorTouches(touches, cancelled: false)
            return
        }
        if let t = pointerTouch(touches), let press = decisionPress {
            decisionPress = nil
            let location = t.location(in: view)
            if !press.moved && inputLayout == press.layout &&
                hypot(location.x - press.point.x, location.y - press.point.y) <= 8 {
                _ = tapChapter(at: location)
            }
            return
        }
        guard let t = pointerTouch(touches), let button = pointerButton else { return super.touchesEnded(touches, with: event) }
        let location = t.location(in: view)
        let p = renderer.readingChapter != 0 && renderer.readingRect.contains(location)
            ? CGPoint(x: -1, y: -1) : renderer.gamePoint(from: location)
        AppleHost_PointerButton(button, 0, Int32(p.x), Int32(p.y))
        pointerButton = nil
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        if editorOwnsInput {
            finishEditorTouches(touches, cancelled: true)
            return
        }
        decisionPress = nil
        touchesEnded(touches, with: event)
    }
    #endif

    private func click(button: Int32, at p: CGPoint) {
        let x = Int32(p.x), y = Int32(p.y)
        fputs("input: click \(button) at \(x),\(y) (view \(view.bounds.size), picture \(renderer.contentRect))\n", stderr)
        AppleHost_PointerMove(x, y)
        AppleHost_PointerButton(button, 1, x, y)
        let generation = inputGeneration
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) { [weak self] in
            guard let self, self.inputGeneration == generation else { return }
            AppleHost_PointerButton(button, 0, x, y)
        }
    }

    @objc private func cancelInput() {
        inputGeneration += 1
        scrollingPicture = false
        holdingCtrl = false
        stickVelocity = .zero
        #if os(iOS)
        gamepadInput.suspend()
        storyHaptics.cancel()
        releaseReadingHold()
        cancelEditorSequence()
        editorContacts.removeAll()
        dialogueSwipeStart = nil
        pointerButton = nil
        decisionPress = nil
        tapStart = nil
        featherStart = nil
        touchFeather.alpha = 0
        #endif
    }

    private func setCtrl(_ down: Bool) {
        guard down != holdingCtrl else { return }
        holdingCtrl = down
        AppleHost_Key(VK.control, down ? 1 : 0)
    }

    // MARK: - the Apple TV remote and game controllers: a virtual pointer

    #if os(tvOS)
    @objc private func remotePan(_ r: UIPanGestureRecognizer) {
        let t = r.translation(in: view)
        r.setTranslation(.zero, in: view)
        moveCursor(by: CGVector(dx: t.x * 1.6, dy: t.y * 1.6))
    }
    #endif

    private func moveCursor(by delta: CGVector) {
        let size = renderer.gameSize
        virtualCursor.x = min(max(virtualCursor.x + delta.dx, 0), size.width - 1)
        virtualCursor.y = min(max(virtualCursor.y + delta.dy, 0), size.height - 1)
        renderer.cursor = virtualCursor
        AppleHost_PointerMove(Int32(virtualCursor.x), Int32(virtualCursor.y))
    }

    @objc private func stepCursor(_ link: CADisplayLink) {
        #if os(iOS)
        applyOrientationPreference()
        updateTouchFeather()
        pollSaveTransfers?(self)
        updateNotice.onPresentation(renderer.readingChapter, in: self)
        gamepadInput.refreshAvailability()
        #endif
        guard stickVelocity != .zero else { return }
        let speed: CGFloat = 900 // game pixels per second at full deflection
        moveCursor(by: CGVector(dx: stickVelocity.dx * speed * link.duration, dy: -stickVelocity.dy * speed * link.duration))
    }

    #if !os(iOS)
    private func installControllers() {
        NotificationCenter.default.addObserver(forName: .GCControllerDidConnect, object: nil, queue: .main) { [weak self] note in
            if let c = note.object as? GCController { self?.attach(c) }
        }
        GCController.controllers().forEach(attach)
    }

    private func attach(_ controller: GCController) {
        guard let pad = controller.extendedGamepad else { return }
        pad.leftThumbstick.valueChangedHandler = { [weak self] _, x, y in
            let dead: Float = 0.15
            self?.stickVelocity = CGVector(dx: CGFloat(abs(x) > dead ? x : 0), dy: CGFloat(abs(y) > dead ? y : 0))
            if self?.stickVelocity != .zero { self?.showCursor() }
        }
        pad.buttonA.pressedChangedHandler = { [weak self] _, _, pressed in self?.cursorButton(0, pressed) }
        pad.buttonB.pressedChangedHandler = { [weak self] _, _, pressed in self?.cursorButton(1, pressed) }
        pad.rightTrigger.pressedChangedHandler = { [weak self] _, _, pressed in self?.setCtrl(pressed) }
        pad.dpad.up.pressedChangedHandler = { _, _, pressed in if pressed { AppleHost_Wheel(120) } }
        pad.dpad.down.pressedChangedHandler = { _, _, pressed in if pressed { AppleHost_Wheel(-120) } }
    }
    #endif

    /// The pointer appears once a controller or the remote is used, and goes away with a touch.
    private func showCursor() {
        if renderer.cursor == nil { renderer.cursor = virtualCursor }
    }

    private func cursorButton(_ button: Int32, _ down: Bool) {
        showCursor()
        AppleHost_SetTouchInput(0)
        AppleHost_PointerButton(button, down ? 1 : 0, Int32(virtualCursor.x), Int32(virtualCursor.y))
    }

    // MARK: - keys and the remote's buttons

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        var handled = false
        for press in presses {
            #if os(tvOS)
            switch press.type {
            case .select: cursorButton(0, true); handled = true; continue
            case .menu: cursorButton(1, true); handled = true; continue
            case .playPause: setCtrl(true); handled = true; continue
            case .upArrow: AppleHost_Wheel(120); handled = true; continue
            case .downArrow: AppleHost_Wheel(-120); handled = true; continue
            default: break
            }
            #endif
            if let key = press.key, let vk = VK.from(key.keyCode) {
                AppleHost_Key(vk, 1)
                handled = true
            }
        }
        if !handled { super.pressesBegan(presses, with: event) }
    }

    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        var handled = false
        for press in presses {
            #if os(tvOS)
            switch press.type {
            case .select: cursorButton(0, false); handled = true; continue
            case .menu: cursorButton(1, false); handled = true; continue
            case .playPause: setCtrl(false); handled = true; continue
            case .upArrow, .downArrow: handled = true; continue
            default: break
            }
            #endif
            if let key = press.key, let vk = VK.from(key.keyCode) {
                AppleHost_Key(vk, 0)
                handled = true
            }
        }
        if !handled { super.pressesEnded(presses, with: event) }
    }

    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        pressesEnded(presses, with: event)
    }

    // MARK: - the engine's message boxes

    private func presentMessageBox(text: String, caption: String, flags: UInt32, answer: @escaping (Int32) -> Void) {
        let alert = UIAlertController(title: caption, message: text, preferredStyle: .alert)
        for button in MessageBoxButtons.buttons(for: flags) {
            alert.addAction(UIAlertAction(title: button.title, style: .default) { _ in answer(button.id) })
        }
        present(alert, animated: true)
    }
}

/// Windows virtual-key codes of the keys a player may press.
enum VK {
    static let control: Int32 = 0x11

    static func from(_ code: UIKeyboardHIDUsage) -> Int32? {
        guard let usage = UInt32(exactly: code.rawValue) else { return nil }
        let key = Keyboard_VirtualKeyFromHid(usage)
        return key == 0 ? nil : key
    }
}
