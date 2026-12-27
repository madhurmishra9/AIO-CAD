# Releasing

What the owner does to bring out a version. Nothing here is needed to build or to use the app.

## Every release

1. Set the version in `app/pubspec.yaml` (`1.2.3+N`; N, the build number, goes up by one every time), `app/lib/src/version.dart` and `core/CMakeLists.txt`. A test compares them.
2. Write what is new in `CHANGELOG.md` and in `packaging/linux/io.github.madhurmishra9.aiocad.metainfo.xml`, and for Google Play in `fastlane/metadata/android/en-US/changelogs/N.txt`.
3. Merge to `main`, and wait until CI is green.
4. Tag that commit and push the tag: `git tag v1.2.3 && git push origin v1.2.3`. The workflow *Release* makes the packages and a **draft** release.
5. Open the draft under *Releases*. Try at least one package. Then press *Publish*. From then on, the app's own check for new versions finds it.

The packages can be tried without a release: *Actions* → *Release* → *Run workflow*. Warnings in that run say which keys are missing.

## Keys

They are kept as secrets of the repository (*Settings* → *Secrets and variables* → *Actions*). Without them, everything still works except what is said here. **None costs anything except Apple's and Google's accounts, and a Windows certificate, if you want one.**

### Android

Make the key once, and keep a copy in a safe place. **If it is lost, nobody can update the app they have.**

```bash
keytool -genkeypair -keystore release.jks -alias aio-cad -keyalg RSA -keysize 4096 -validity 10000
base64 -w0 release.jks     # this text is the secret ANDROID_KEYSTORE
```

| Secret | |
|---|---|
| `ANDROID_KEYSTORE` | the text above |
| `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_PASSWORD` | the passwords you chose (usually the same one) |
| `ANDROID_KEY_ALIAS` | `aio-cad` |

Without them, there are no Android packages in the release. To build with the key on your own computer, write `app/android/key.properties` (it is ignored by git) with `storeFile`, `storePassword`, `keyAlias` and `keyPassword`.

**Google Play** (an account costs 25 US$ once): upload the `.aab` from the artifact `store-google-play`. The texts and pictures are in `fastlane/metadata/android/en-US`. The privacy statement is `app/assets/guide/privacy.md`; Play wants its address: `https://github.com/madhurmishra9/aio-cad/blob/main/app/assets/guide/privacy.md`. Under *Data safety*: no data collected, no data shared. New personal accounts must first run a test with a number of testers; Play's console says how many.

**F-Droid** builds apps itself and asks for no key or money. It needs Filament and OCCT built from source, which is work we haven't done.

### macOS

Apple's developer programme costs 99 US$ a year. Without it, there is no disk image in the release, only in the artifact `test-macos`. It works, but macOS makes the person allow it under *System Settings → Privacy & Security*.

| Secret | |
|---|---|
| `MACOS_CERTIFICATE`, `MACOS_CERTIFICATE_PASSWORD` | a *Developer ID Application* certificate, exported from Keychain Access as `.p12`: its base64 text, and its password |
| `MACOS_IDENTITY` | its name, `Developer ID Application: … (TEAMID)` |
| `APP_STORE_KEY`, `APP_STORE_KEY_ID`, `APP_STORE_ISSUER` | an App Store Connect API key (*Users and Access → Integrations*): the text of the `.p8` file, its ID, and the issuer. Notarising needs it |

### iOS

**First decide question Q13 of ADR-004.** Apple's terms for the App Store and the GPL don't fit together without an exception from everyone who holds copyright in the app. For our own code that is you; for the libraries it has to be looked at one by one, best by a lawyer.

With the three `APP_STORE_…` secrets above (the key's role must be *Admin*) and `APPLE_TEAM_ID`, the workflow makes a signed IPA in the artifact `store-apple`. Upload it with Apple's *Transporter*. TestFlight takes the same file.

### Windows

The installer works without a certificate, but Windows' SmartScreen warns until enough people have used it. With one in a file, set `WINDOWS_CERTIFICATE` (the `.pfx` as base64) and `WINDOWS_CERTIFICATE_PASSWORD`. Newer certificates live in hardware or in a cloud service and don't come as a file; then `packaging/windows/sign.ps1` has to call that service's tool.

**Microsoft Store:** it signs the app itself, so it needs no certificate. Reserve the name in Partner Center, and copy the three values under *Product identity* into the repository's *variables* (not secrets) `MSIX_IDENTITY`, `MSIX_PUBLISHER` and `MSIX_PUBLISHER_NAME`. Upload the `.msix` from the artifact `store-microsoft`.

### Linux

Nothing is needed. The Flatpak in the release is installed from its file (`flatpak install --user FILE`) and isn't updated by itself; the app can look for new versions.

**Flathub isn't possible for now.** Its [requirements](https://docs.flathub.org/docs/for-app-authors/requirements) (read on 2026-12-24) ask for more than we have:
- Everything must be built from source, without a network. We use Filament's prebuilt libraries, and Flutter fetches its own parts.
- The manifest must have no AI-generated or AI-assisted content, and the same material in the app itself must be disclosed. Ours was written by Claude, as was most of the app. Someone would have to write the manifest themselves and open the pull request by hand.
- An app ID has to match the address of its repository. For `github.com/madhurmishra9/aio-cad` that would be `io.github.madhurmishra9.aio_cad`.
- Access to the whole home folder needs a good reason.

## If something goes wrong

- *The draft lacks a package:* its job failed or its key is missing. The run says which. Delete the draft and the tag, put it right, and tag again. A published release isn't changed any more: bring out the next version.
- *The tag starts nothing:* GitHub skips every workflow for a commit whose message contains `[skip ci]`, tags included. A squash merge copies the messages of all its commits, so take those lines out of the message when merging. If it has happened (it did for 1.0.0), start the workflow by hand on the tag: *Actions* → *Release* → *Run workflow*, and choose the tag under *Use workflow from*. It makes the draft as well.
- *No Mac runner comes:* GitHub has few. The other packages don't wait for it beyond the job's own limit; run it again later (*Re-run failed jobs*).
