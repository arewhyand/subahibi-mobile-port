import CoreGraphics
import Metal
import MetalKit

/// Draws the engine's window image (and the movie playing over it) into an
/// MTKView, scaled to fit with black bars.  The image is uploaded only when
/// the engine presented something new, so a still scene costs nothing.
final class Renderer: NSObject, MTKViewDelegate {
    private let device: MTLDevice
    private let queue: MTLCommandQueue
    private let opaquePipeline: MTLRenderPipelineState
    private let blendPipeline: MTLRenderPipelineState
    private let linear: MTLSamplerState

    private var gameTexture: MTLTexture?
    private var readingArt: MTLTexture?
    private var readingPanel: MTLTexture?
    private var readingBackdrop: MTLTexture?
    private var readingTextureChapter: UInt32 = 0
    private var dialogueSource = MobileViewport_t()
    private var storyPicture = CGRect.zero
    private var storySafe = CGRect.zero
    private var movieTexture: MTLTexture?
    private var movieBackdrop: MTLTexture?
    private var movieColors = [UInt32](repeating: 0, count: 16)
    private var startupIntroFrame = false
    private var startupMatte: UInt32 = 0
    private var cursorTexture: MTLTexture?
    private var frameSerial: UInt32 = 0
    private var movieSerial: UInt32 = 0
    private var movieRect = CGRect.zero // in game pixels
    private(set) var movieShown = false
    private var needsRedraw = true

    /// The game's client size (1280 x 960 for this game once the engine created its window).
    private(set) var gameSize = CGSize(width: 1280, height: 960)
    /// The picture's rectangle in the view, in points (for mapping input).
    private(set) var contentRect = CGRect.zero
    private(set) var readingRect = CGRect.zero
    private(set) var readingChapter: UInt32 = 0
    private var readingControlsRect = CGRect.zero

    /// The pointer drawn by the renderer (Apple TV remote, game controllers), in game pixels; nil hides it.
    var cursor: CGPoint? {
        didSet { if cursor != oldValue { needsRedraw = true } }
    }

    init?(view: MTKView) {
        guard let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue(),
              let library = try? device.makeLibrary(source: Self.shaderSource, options: nil) else { return nil }
        self.device = device
        self.queue = queue
        view.device = device
        view.colorPixelFormat = .bgra8Unorm
        view.framebufferOnly = true
        view.clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)
        view.preferredFramesPerSecond = 60

        let desc = MTLRenderPipelineDescriptor()
        desc.vertexFunction = library.makeFunction(name: "quad_vertex")
        desc.fragmentFunction = library.makeFunction(name: "opaque_fragment")
        desc.colorAttachments[0].pixelFormat = view.colorPixelFormat
        let blend = MTLRenderPipelineDescriptor()
        blend.vertexFunction = desc.vertexFunction
        blend.fragmentFunction = library.makeFunction(name: "blend_fragment")
        blend.colorAttachments[0].pixelFormat = view.colorPixelFormat
        blend.colorAttachments[0].isBlendingEnabled = true
        blend.colorAttachments[0].sourceRGBBlendFactor = .one
        blend.colorAttachments[0].destinationRGBBlendFactor = .oneMinusSourceAlpha
        blend.colorAttachments[0].sourceAlphaBlendFactor = .one
        blend.colorAttachments[0].destinationAlphaBlendFactor = .oneMinusSourceAlpha
        guard let opaque = try? device.makeRenderPipelineState(descriptor: desc),
              let blended = try? device.makeRenderPipelineState(descriptor: blend) else { return nil }
        opaquePipeline = opaque
        blendPipeline = blended

        let samp = MTLSamplerDescriptor()
        samp.minFilter = .linear
        samp.magFilter = .linear
        samp.sAddressMode = .clampToEdge
        samp.tAddressMode = .clampToEdge
        guard let sampler = device.makeSamplerState(descriptor: samp) else { return nil }
        linear = sampler
        super.init()
        cursorTexture = Self.makeCursor(device: device)
    }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {
        needsRedraw = true
    }

    /// A view point to game pixels, clamped to the picture.
    func gamePoint(from viewPoint: CGPoint) -> CGPoint {
        if readingChapter == 0, dialogueSource.width > 0, readingRect.contains(viewPoint) {
            var x = dialogueSource.x + Int32((viewPoint.x - readingRect.minX) / readingRect.width * CGFloat(dialogueSource.width))
            var y = dialogueSource.y + Int32((viewPoint.y - readingRect.minY) / readingRect.height * CGFloat(dialogueSource.height))
            Reading_DialoguePoint(dialogueSource, &x, &y)
            return CGPoint(x: CGFloat(x), y: CGFloat(y))
        }
        guard contentRect.width > 0, contentRect.height > 0 else { return .zero }
        let x = (viewPoint.x - contentRect.minX) / contentRect.width * gameSize.width
        let y = (viewPoint.y - contentRect.minY) / contentRect.height * gameSize.height
        return CGPoint(x: min(max(x, 0), gameSize.width - 1), y: min(max(y, 0), gameSize.height - 1))
    }

    func dockSlot(at viewPoint: CGPoint) -> Int32 {
        guard readingChapter == 0, !movieShown, dialogueSource.width > 0,
              readingRect.contains(viewPoint) else { return -1 }
        let x = dialogueSource.x + Int32((viewPoint.x - readingRect.minX) / readingRect.width * CGFloat(dialogueSource.width))
        let y = dialogueSource.y + Int32((viewPoint.y - readingRect.minY) / readingRect.height * CGFloat(dialogueSource.height))
        return Reading_DockSlotAt(dialogueSource, x, y)
    }

    func isDockMenu(_ viewPoint: CGPoint, gamePoint: CGPoint) -> Bool {
        readingChapter == 0 && Reading_DockMenuVisible(dialogueSource) != 0 &&
            readingRect.contains(viewPoint) &&
            Reading_DockMenuHit(Int32(gamePoint.x), Int32(gamePoint.y)) != 0
    }

    #if os(iOS)
    var customHudMenuPoint: CGPoint? {
        guard !movieShown, readingChapter == 0, HudLayout_Source(dialogueSource) != 0 else { return nil }
        return CGPoint(x: gameSize.width / 2, y: gameSize.height / 2)
    }

    var portraitDialoguePoint: CGPoint? {
        guard !movieShown, readingChapter == 0, dialogueSource.width > 0, dialogueSource.height > 0,
              (HudLayout_PortraitSource(dialogueSource) != 0 || CGFloat(dialogueSource.height) < gameSize.height) else { return nil }
        return CGPoint(x: gameSize.width / 2, y: gameSize.height / 2)
    }

    func backdropAdvancePoint(at viewPoint: CGPoint) -> CGPoint? {
        if readingChapter == 0, !movieShown, AppleHost_ReadingWindowHidden() != 0,
           !contentRect.isEmpty, !contentRect.contains(viewPoint) {
            return CGPoint(x: gameSize.width / 2, y: gameSize.height / 2)
        }
        guard Reading_TapAnywhereEnabled() != 0, let point = portraitDialoguePoint,
              !contentRect.isEmpty, !readingRect.isEmpty,
              !contentRect.contains(viewPoint), !readingRect.contains(viewPoint),
              !readingControlsRect.contains(viewPoint) else { return nil }
        return point
    }
    #endif

    func draw(in view: MTKView) {
        let frameRate = Reading_LowPowerEnabled() == 0 ? 60 : 30
        if view.preferredFramesPerSecond != frameRate {
            view.preferredFramesPerSecond = frameRate
        }
        let region = Self.outputRegion(in: view)
        let drawable = view.drawableSize
        #if os(iOS)
        let output = MobileViewport_t(x: 0, y: 0, width: Int32(drawable.width.rounded()),
                                      height: Int32(drawable.height.rounded()))
        AppleHost_SetReadingViewport(output, region, Int32((12 * view.contentScaleFactor).rounded()))
        #endif
        #if os(iOS)
        let previouslyShowingIntro = startupIntroFrame
        #endif
        let uploaded = uploadFrame()
        #if os(iOS)
        let previouslyShowingMovie = movieShown
        #endif
        let movie = uploadMovie()
        #if os(iOS)
        if previouslyShowingMovie != movieShown || previouslyShowingIntro != startupIntroFrame {
            view.setNeedsLayout()
        }
        #endif
        let scale = view.contentScaleFactor
        var fit = Self.fitRect(content: gameSize, in: view)
        var panel = CGRect.zero
        var controls = CGRect.zero
        var presentingReading = false
        #if os(iOS)
        if !movieShown, !startupIntroFrame, let readingPanel, readingArt != nil {
            var layout = ReadingLayout_t()
            let pictureWidth = Int32(gameSize.width), pictureHeight = Int32(gameSize.height)
            let panelWidth = Int32(readingPanel.width), panelHeight = Int32(readingPanel.height)
            let gap = Int32((12 * scale).rounded())
            let controlsWidth = Int32((112 * scale).rounded()), controlsHeight = Int32((48 * scale).rounded())
            let fits: Int32
            if PortraitPanel_IsRouteChoice(readingTextureChapter) != 0,
               HudLayout_Source(dialogueSource) != 0 {
                fits = HudLayout_GameLayout(&layout, region, dialogueSource, gap)
            } else if PortraitPanel_IsRouteChoice(readingTextureChapter) != 0 {
                fits = RouteChoice_Layout(&layout, region, pictureWidth, pictureHeight,
                                          panelWidth, panelHeight, controlsWidth, controlsHeight, gap)
            } else if readingTextureChapter != 0 {
                let fillsViewport = PortraitPanel_IsSettings(readingTextureChapter) != 0 ||
                    PortraitPanel_IsCoverTitle(readingTextureChapter) != 0 ||
                    PortraitPanel_IsSaveGrid(readingTextureChapter) != 0 || PortraitPanel_IsComposedConfirmation(readingTextureChapter) != 0 ||
                    PortraitPanel_IsHudEditor(readingTextureChapter) != 0 || PortraitPanel_IsBacklog(readingTextureChapter) != 0 ||
                    PortraitPanel_IsLandscapeFullBleed(readingTextureChapter) != 0
                let panelRegion = fillsViewport ? output : region
                fits = PortraitPanel_Layout(&layout, readingTextureChapter, panelRegion, pictureWidth, pictureHeight,
                                             panelWidth, panelHeight, gap)
            } else if HudLayout_Source(dialogueSource) != 0 {
                fits = HudLayout_GameLayout(&layout, region, dialogueSource, gap)
            } else {
                fits = Reading_AuthoredLayout(&layout, region, pictureWidth, pictureHeight,
                                              panelWidth, panelHeight, gap)
            }
            if fits == 1 {
                presentingReading = true
                fit = Self.rect(layout.picture)
                if readingTextureChapter != 0 || dialogueSource.width > 0 {
                    panel = Self.rect(layout.panel)
                }
                controls = Self.rect(layout.controls)
            }
        }
        if !movieShown, !startupIntroFrame, !storyPicture.isEmpty, storySafe == Self.rect(region) {
            fit = storyPicture
        }
        #endif
        let points = CGAffineTransform(scaleX: 1 / scale, y: 1 / scale)
        let nextRect = fit.applying(points)
        let nextReadingRect = panel.applying(points)
        let nextControls = controls.applying(points)
        let nextChapter = nextReadingRect.isEmpty ? 0 : readingTextureChapter
        if nextControls != readingControlsRect || nextChapter != readingChapter || nextReadingRect.isEmpty != readingRect.isEmpty {
            readingChapter = nextChapter
            readingControlsRect = nextControls
            view.setNeedsLayout()
        }
        if nextRect != contentRect || nextReadingRect != readingRect {
            contentRect = nextRect
            readingRect = nextReadingRect
            needsRedraw = true
        }
        guard uploaded || movie || needsRedraw else { return }
        guard let pass = view.currentRenderPassDescriptor, let target = view.currentDrawable,
              let commands = queue.makeCommandBuffer() else { return }
        let matte = startupIntroFrame && !movieShown ? startupMatte : 0
        pass.colorAttachments[0].clearColor = MTLClearColor(
            red: Double((matte >> 16) & 255) / 255,
            green: Double((matte >> 8) & 255) / 255,
            blue: Double(matte & 255) / 255, alpha: 1)
        guard let encoder = commands.makeRenderCommandEncoder(descriptor: pass) else { return }
        needsRedraw = false
        let backdrop = movieShown ? movieBackdrop : readingBackdrop
        if !startupIntroFrame, (!movieShown || region.width < region.height), let backdrop {
            encoder.setRenderPipelineState(opaquePipeline)
            draw(texture: backdrop, in: CGRect(origin: .zero, size: drawable), drawable: drawable, encoder: encoder)
        }
        if (!movieShown || region.width >= region.height), !fit.isEmpty,
           let tex = presentingReading ? readingArt : gameTexture {
            encoder.setRenderPipelineState(opaquePipeline)
            if startupIntroFrame, !movieShown {
                drawStartup(texture: tex, fit: fit, drawable: drawable, encoder: encoder)
            } else {
                draw(texture: tex, in: fit, drawable: drawable, encoder: encoder)
            }
        }
        if !panel.isEmpty, let readingPanel {
            let translucent = dialogueSource.width > 0 || PortraitPanel_IsConfirmation(nextChapter) != 0 ||
                PortraitPanel_IsRouteChoice(nextChapter) != 0
            encoder.setRenderPipelineState(translucent ? blendPipeline : opaquePipeline)
            draw(texture: readingPanel, in: panel, drawable: drawable, encoder: encoder)
            if HudLayout_Source(dialogueSource) == 0, dialogueSource.height == Int32(gameSize.height), panel.minY > 0 {
                let top = 0.5 / Float(readingPanel.height)
                let margin = CGRect(x: panel.minX, y: 0, width: panel.width, height: panel.minY)
                draw(texture: readingPanel, in: margin, drawable: drawable, encoder: encoder,
                     sample: SIMD4<Float>(0, top, 1, top))
            }
            if HudLayout_Source(dialogueSource) == 0, dialogueSource.width > 0, panel.maxY < drawable.height {
                let bottom = 1 - 0.5 / Float(readingPanel.height)
                let margin = CGRect(x: panel.minX, y: panel.maxY, width: panel.width,
                                    height: drawable.height - panel.maxY)
                draw(texture: readingPanel, in: margin, drawable: drawable, encoder: encoder,
                     sample: SIMD4<Float>(0, bottom, 1, bottom))
            }
        }
        if movieShown, let tex = movieTexture {
            let r = CGRect(x: fit.minX + movieRect.minX / gameSize.width * fit.width,
                           y: fit.minY + movieRect.minY / gameSize.height * fit.height,
                           width: movieRect.width / gameSize.width * fit.width,
                           height: movieRect.height / gameSize.height * fit.height)
            encoder.setRenderPipelineState(opaquePipeline)
            draw(texture: tex, in: r, drawable: drawable, encoder: encoder)
        }
        if !startupIntroFrame, let c = cursor, let tex = cursorTexture {
            let size = 40.0 * Double(scale) * max(1.0, Double(fit.height) / 1080.0)
            let p = CGPoint(x: fit.minX + c.x / gameSize.width * fit.width, y: fit.minY + c.y / gameSize.height * fit.height)
            encoder.setRenderPipelineState(blendPipeline)
            draw(texture: tex, in: CGRect(x: p.x, y: p.y, width: size, height: size), drawable: drawable, encoder: encoder)
        }
        encoder.endEncoding()
        commands.present(target)
        commands.commit()
    }

    private func drawStartup(texture: MTLTexture, fit: CGRect, drawable: CGSize, encoder: MTLRenderCommandEncoder) {
        let output = MobileViewport_t(x: 0, y: 0, width: Int32(drawable.width), height: Int32(drawable.height))
        let picture = MobileViewport_t(x: Int32(fit.minX), y: Int32(fit.minY),
                                       width: Int32(fit.width), height: Int32(fit.height))
        var source = [MobileViewport_t](repeating: MobileViewport_t(), count: 9)
        var destination = source
        let count = MobileViewport_StartupPieces(Int32(texture.width), Int32(texture.height), output,
                                                picture, &source, &destination)
        let width = Float(texture.width), height = Float(texture.height)
        for index in 0..<Int(count) {
            let src = source[index]
            let xInset: Float = src.width == 1 ? 0.5 : 0
            let yInset: Float = src.height == 1 ? 0.5 : 0
            let sample = SIMD4<Float>((Float(src.x) + xInset) / width,
                                      (Float(src.y) + yInset) / height,
                                      (Float(src.x + src.width) - xInset) / width,
                                      (Float(src.y + src.height) - yInset) / height)
            draw(texture: texture, in: Self.rect(destination[index]), drawable: drawable, encoder: encoder,
                 sample: sample)
        }
    }

    private func draw(texture: MTLTexture, in rect: CGRect, drawable: CGSize, encoder: MTLRenderCommandEncoder,
                      sample: SIMD4<Float> = SIMD4<Float>(0, 0, 1, 1)) {
        var ndc = SIMD4<Float>(Float(rect.minX / drawable.width * 2 - 1), Float(1 - rect.minY / drawable.height * 2),
                               Float(rect.maxX / drawable.width * 2 - 1), Float(1 - rect.maxY / drawable.height * 2))
        encoder.setVertexBytes(&ndc, length: MemoryLayout<SIMD4<Float>>.size, index: 0)
        var uv = sample
        encoder.setVertexBytes(&uv, length: MemoryLayout<SIMD4<Float>>.size, index: 1)
        encoder.setFragmentTexture(texture, index: 0)
        encoder.setFragmentSamplerState(linear, index: 0)
        encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
    }

    /// The engine's window image, when it changed since the last upload.
    private func uploadFrame() -> Bool {
        var frame = AppleHostFrame_t()
        guard AppleHost_LockFrame(frameSerial, &frame) == 1 else { return false }
        defer { AppleHost_UnlockFrame() }
        let w = Int(frame.width), h = Int(frame.height)
        guard w > 0, h > 0, let pixels = frame.pixels else { return false }
        if gameTexture?.width != w || gameTexture?.height != h {
            gameTexture = makeTexture(width: w, height: h)
            gameSize = CGSize(width: w, height: h)
        }
        gameTexture?.replace(region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0, withBytes: pixels,
                             bytesPerRow: Int(frame.pitch))
        startupIntroFrame = frame.startupIntro != 0
        startupMatte = frame.startupMatte
        storyPicture = Self.rect(frame.storyPicture)
        storySafe = Self.rect(frame.storySafe)
        let rw = Int(frame.readingWidth), rh = Int(frame.readingHeight)
        if rw > 0, rh > 0, let art = frame.readingArt, let panel = frame.readingPanel {
            readingArt = uploadedTexture(readingArt, pixels: art, width: w, height: h)
            readingPanel = uploadedTexture(readingPanel, pixels: panel, width: rw, height: rh)
            readingTextureChapter = frame.readingChapter
            dialogueSource = frame.dialogueSource
        } else {
            readingArt = nil
            readingPanel = nil
            readingTextureChapter = 0
            dialogueSource = MobileViewport_t()
        }
        if let backdrop = frame.readingBackdrop, frame.readingBackdropWidth > 0, frame.readingBackdropHeight > 0 {
            readingBackdrop = uploadedTexture(readingBackdrop, pixels: backdrop, width: Int(frame.readingBackdropWidth),
                                                height: Int(frame.readingBackdropHeight))
        } else {
            readingBackdrop = nil
        }
        frameSerial = frame.serial
        return true
    }

    private func uploadedTexture(_ existing: MTLTexture?, pixels: UnsafePointer<UInt32>, width: Int, height: Int) -> MTLTexture? {
        var texture = existing
        if texture?.width != width || texture?.height != height {
            texture = makeTexture(width: width, height: height)
        }
        texture?.replace(region: MTLRegionMake2D(0, 0, width, height), mipmapLevel: 0,
                         withBytes: pixels, bytesPerRow: width * MemoryLayout<UInt32>.stride)
        return texture
    }

    /// The movie's frame, when it changed; drops the overlay when the movie is over.
    private func uploadMovie() -> Bool {
        var movie = AppleHostMovieFrame_t()
        var playing: Int32 = 0
        let locked = AppleHost_LockMovieFrame(movieSerial, &movie, &playing) == 1
        if !locked {
            if playing == 0 && movieShown {
                movieShown = false
                return true
            }
            return false
        }
        defer { AppleHost_UnlockMovieFrame() }
        let w = Int(movie.width), h = Int(movie.height)
        guard w > 0, h > 0, let pixels = movie.pixels else { return false }
        if movieTexture?.width != w || movieTexture?.height != h {
            movieTexture = makeTexture(width: w, height: h)
        }
        movieTexture?.replace(region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0, withBytes: pixels,
                              bytesPerRow: Int(movie.pitch))
        let oldBackdrop = movieBackdrop
        movieBackdrop = movieColors.withUnsafeMutableBufferPointer { buffer in
            guard let colors = buffer.baseAddress, AppleHost_MovieBackdrop(&movie, colors) != 0
            else { return nil }
            return uploadedTexture(oldBackdrop, pixels: colors, width: 4, height: 4)
        }
        movieRect = CGRect(x: Int(movie.x), y: Int(movie.y), width: Int(movie.w), height: Int(movie.h))
        movieSerial = movie.serial
        movieShown = true
        return true
    }

    private func makeTexture(width: Int, height: Int) -> MTLTexture? {
        let desc = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: width, height: height,
                                                            mipmapped: false)
        desc.usage = .shaderRead
        #if os(macOS)
        desc.storageMode = .managed
        #else
        desc.storageMode = .shared
        #endif
        return device.makeTexture(descriptor: desc)
    }

    /// Fit the full authored picture inside the actual mobile safe area.
    static func fitRect(content: CGSize, in view: MTKView) -> CGRect {
        rect(MobileViewport_Fit(Int32(content.width), Int32(content.height), outputRegion(in: view)))
    }

    private static func outputRegion(in view: MTKView) -> MobileViewport_t {
        let size = view.drawableSize
        let viewport = MobileViewport_t(x: 0, y: 0, width: Int32(size.width.rounded()), height: Int32(size.height.rounded()))
        #if os(iOS)
        let insets = view.safeAreaInsets
        let scale = view.contentScaleFactor
        let safe = MobileViewport_Inset(viewport, Int32((insets.left * scale).rounded(.up)),
                                       Int32((insets.top * scale).rounded(.up)),
                                       Int32((insets.right * scale).rounded(.up)),
                                       Int32((insets.bottom * scale).rounded(.up)))
        return MobileViewport_CenterLandscape(viewport, safe)
        #else
        return viewport
        #endif
    }

    private static func rect(_ fit: MobileViewport_t) -> CGRect {
        return CGRect(x: CGFloat(fit.x), y: CGFloat(fit.y), width: CGFloat(fit.width), height: CGFloat(fit.height))
    }

    /// The shaders, compiled when the renderer starts (no Metal toolchain is
    /// needed to build the project).
    private static let shaderSource = """
#include <metal_stdlib>
using namespace metal;

// A textured rectangle: `rect` is (left, top, right, bottom) in normalised device coordinates.
struct QuadOut
{
	float4 position [[position]];
	float2 uv;
};

vertex QuadOut quad_vertex(uint vid [[vertex_id]], constant float4& rect [[buffer(0)]],
                          constant float4& sample [[buffer(1)]])
{
	float2 uv = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
	QuadOut o;
	o.position = float4(mix(rect.x, rect.z, uv.x), mix(rect.y, rect.w, uv.y), 0.0, 1.0);
	o.uv = mix(sample.xy, sample.zw, uv);
	return o;
}

// The engine's picture: 0x00RRGGBB words, read as BGRA with an alpha the engine leaves at 0.
fragment float4 opaque_fragment(QuadOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler smp [[sampler(0)]])
{
	return float4(tex.sample(smp, in.uv).rgb, 1.0);
}

// The cursor of the remote / a game controller: premultiplied alpha.
fragment float4 blend_fragment(QuadOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler smp [[sampler(0)]])
{
	return tex.sample(smp, in.uv);
}
"""

    /// An arrow pointer drawn with Core Graphics (premultiplied BGRA).
    private static func makeCursor(device: MTLDevice) -> MTLTexture? {
        let size = 64
        guard let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: size * 4,
                                  space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue
                                      | CGBitmapInfo.byteOrder32Little.rawValue) else { return nil }
        ctx.translateBy(x: 0, y: CGFloat(size))
        ctx.scaleBy(x: 1, y: -1)
        let path = CGMutablePath()
        path.move(to: CGPoint(x: 4, y: 4))
        path.addLine(to: CGPoint(x: 4, y: 52))
        path.addLine(to: CGPoint(x: 16, y: 40))
        path.addLine(to: CGPoint(x: 26, y: 60))
        path.addLine(to: CGPoint(x: 34, y: 56))
        path.addLine(to: CGPoint(x: 24, y: 37))
        path.addLine(to: CGPoint(x: 40, y: 37))
        path.closeSubpath()
        ctx.setShadow(offset: CGSize(width: 2, height: -2), blur: 4, color: CGColor(gray: 0, alpha: 0.6))
        ctx.addPath(path)
        ctx.setFillColor(CGColor(gray: 1, alpha: 1))
        ctx.fillPath()
        ctx.setShadow(offset: .zero, blur: 0, color: nil)
        ctx.addPath(path)
        ctx.setStrokeColor(CGColor(gray: 0, alpha: 1))
        ctx.setLineWidth(3)
        ctx.strokePath()
        guard let data = ctx.data else { return nil }
        let desc = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: size, height: size, mipmapped: false)
        desc.usage = .shaderRead
        let tex = device.makeTexture(descriptor: desc)
        tex?.replace(region: MTLRegionMake2D(0, 0, size, size), mipmapLevel: 0, withBytes: data, bytesPerRow: size * 4)
        return tex
    }
}
