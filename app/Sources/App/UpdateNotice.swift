#if os(iOS)
import UIKit

@MainActor
final class UpdateNotice {
    private struct Asset: Decodable {
        let name: String
        let state: String
    }

    private struct Release: Decodable {
        let tag_name: String
        let body: String?
        let draft: Bool
        let prerelease: Bool
        let assets: [Asset]
    }

    private static let dismissedKey = "ignoredPublicRelease"
    private var request: Task<Void, Never>?
    private var checked = false
    private var pending: (release: Release, installed: String, build: Int32)?
    private weak var alert: UIAlertController?

    func onPresentation(_ chapter: UInt32, in controller: UIViewController) {
        // The exact base identity is the inert screen used by transitions.
        guard PortraitPanel_IsCoverTitle(chapter) != 0, chapter != PORTRAIT_COVER_TITLE_SERIAL,
              controller.viewIfLoaded?.window?.windowScene?.activationState == .foregroundActive,
              controller.presentedViewController == nil else { return }
        if !checked {
            checked = true
            guard let installed = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String,
                  let url = URL(string: SUBAHIBI_RELEASE_API) else { return }
            request = Task { [weak self] in
                var req = URLRequest(url: url, timeoutInterval: 5)
                req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
                guard let (data, response) = try? await URLSession.shared.data(for: req),
                      let http = response as? HTTPURLResponse, http.statusCode == 200,
                      http.url?.host == url.host, data.count <= 256 * 1024,
                      let release = try? JSONDecoder().decode(Release.self, from: data),
                      !release.draft, !release.prerelease, !Task.isCancelled else { return }
                let build = release.assets.lazy.filter { $0.state == "uploaded" }
                    .map { UpdateNotice_Build(installed, release.tag_name, $0.name, 1) }.max() ?? 0
                if build > 0 { self?.pending = (release, installed, build) }
            }
        }
        guard let notice = pending else { return }
        pending = nil
        let key = "\(notice.release.tag_name)#\(notice.build)"
        guard key != UserDefaults.standard.string(forKey: Self.dismissedKey) else { return }
        show(notice.release, installed: notice.installed, build: notice.build, key: key, in: controller)
    }

    func closeFromController() {
        alert?.dismiss(animated: true)
    }

    func stop() {
        request?.cancel()
        pending = nil
    }

    private func show(_ release: Release, installed: String, build: Int32, key: String, in controller: UIViewController) {
        let japanese = Locale.current.language.languageCode?.identifier == "ja"
        let versionTag = release.tag_name.prefix { $0 != "-" }
        let version = versionTag.first == "v" ? versionTag.dropFirst() : versionTag
        var message = (japanese ? "現在のバージョン " : "Installed version ") +
            "\(installed) · Build \(SUBAHIBI_PUBLIC_BUILD)\n" +
            (japanese ? "最新バージョン " : "Available version ") + "\(version) · Build \(build)"
        if let notes = release.body?.trimmingCharacters(in: .whitespacesAndNewlines), !notes.isEmpty {
            let preview = notes.count > 900 ? String(notes.prefix(900)) + "…" : notes
            message += "\n\n" + (japanese ? "更新内容" : "What’s new") + "\n" + preview
        }
        let alert = UIAlertController(title: japanese ? "アップデートがあります" : "Update available",
                                      message: message, preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: japanese ? "リリースを見る" : "View Release", style: .default) { _ in
            if let url = URL(string: SUBAHIBI_RELEASE_PAGE + release.tag_name) {
                UIApplication.shared.open(url)
            }
        })
        alert.addAction(UIAlertAction(title: japanese ? "この更新を再表示しない" : "Don't remind me again",
                                      style: .default) { _ in
            UserDefaults.standard.set(key, forKey: Self.dismissedKey)
        })
        alert.addAction(UIAlertAction(title: japanese ? "閉じる" : "Close", style: .cancel))
        self.alert = alert
        controller.present(alert, animated: true)
    }
}
#endif
