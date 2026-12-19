# SignPath Foundation application packet

Copy the project details below into the SignPath Foundation application. The maintainer must submit the form, complete MFA, provide contact details directly to SignPath, and accept SignPath's terms.

## Project details

- **Project:** Neko FPS
- **Source repository:** https://github.com/TammyIsStuckInMyOven/neko-fps
- **Project page:** https://abdulla.one/neko/
- **Project description:** Neko FPS is a free, open-source Windows frame-rate overlay. It reads local presentation events through the unmodified PresentMon helper and displays FPS, frame time, and 1% low beside a reactive text neko. Profiles and readings stay on the user's computer. It has no account or telemetry service.
- **License:** MIT. The source repository contains the license and notices for the unmodified PresentMon helper, nlohmann/json, and LLVM runtime.
- **Release artifacts to sign:** Neko FPS x64 and ARM64 Windows executables built from this repository's source. PresentMon remains an unmodified upstream executable and is not signed by Neko FPS.
- **Build process:** `build.ps1` pins and verifies its compiler and dependencies, builds x64 and ARM64 from source, runs native x64 tests, and creates portable ZIP files. GitHub Actions builds unsigned validation artifacts; the maintainer reviews releases and signs the project's binaries.

## Maintainer and roles

- **Maintainer:** TammyIsStuckInMyOven — https://github.com/TammyIsStuckInMyOven
- The maintainer is the sole current developer and performs source review, build review, release approval, and signing. There are no additional team members to list.
- Add a contact email and any requested legal name/address in SignPath's form itself. Do not commit private contact details to this repository.

## Public code-signing policy

The repository README publishes this required attribution: “Free code signing provided by SignPath.io, certificate by SignPath Foundation.” The maintainer reviews source changes and build results before approving and signing Neko FPS binaries. Only binaries built from the public source are eligible for signing. Third-party PresentMon is distributed unmodified and retains its upstream signature.

## Privacy

Neko FPS does not upload game names, frame rates, or profiles. The app makes HTTPS requests to `abdulla.one` to check for updates; those requests disclose the user's IP address and requested architecture to the hosting provider. Users can disable automatic update checks. See the public [privacy statement](https://github.com/TammyIsStuckInMyOven/neko-fps#privacy) and [project page](https://abdulla.one/neko/).

## Before submitting

1. Make sure MFA is enabled on the GitHub account and the SignPath account.
2. Open the SignPath Foundation application and provide the maintainer's contact information directly.
3. Accept SignPath's terms and submit this project information.
4. If approved, configure the provided SignPath workflow and replace self-signed release binaries with binaries signed through SignPath. Do not claim trusted publisher signing until that first signed release is published.
