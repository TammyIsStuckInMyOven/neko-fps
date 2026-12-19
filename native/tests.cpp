#include "capture.h"
#include "update.h"
#include <cassert>
#include <iostream>

int main(int argc, char **argv) {
    styles = Json::parse(resource(STYLES));
    assert(defaultKeys[0] == MAKEWORD(VK_F6, HOTKEYF_CONTROL | HOTKEYF_ALT));
    assert(defaultKeys[3] == MAKEWORD(VK_F9, HOTKEYF_CONTROL | HOTKEYF_ALT));
    for (auto mode : moods)
        for (auto tint : tints) {
            Json prefs = defaults;
            prefs["personality"] = mode;
            prefs["color"] = tint;
            for (int rate : {0, 30, 31, 59, 60, 143, 144, 239, 240, 319, 320, 420}) {
                int record = 0;
                auto look = Neko{}.react({rate}, prefs, 2500, false, record);
                assert(look.face.size() == 7);
                if (tint != "Adaptive")
                    assert(look.colour == rgb(styles["colors"][tint]));
            }
        }
    Neko neko;
    int record = 0;
    auto first = neko.react({120}, defaults, 2000, false, record);
    assert(neko.react({150}, defaults, 2300, false, record).face == first.face);
    assert(neko.react({150}, defaults, 3400, false, record).face != first.face);
    assert(neko.react({28}, defaults, 3600, false, record).face == L"(=°Д°=)");
    assert(neko.react({30}, defaults, 3900, true, record).face == L"(=-ω-=)");
    neko.react({61}, defaults, 12000, false, record);
    assert(neko.react({144}, defaults, 12100, false, record).face == L"(=★ω★=)");
    Frames frames;
    for (int i = 0; i <= 100; i++)
        frames.add(i * 0.005, 1000);
    frames.add(0.55, 1000);
    frames.add(0.60, 1000);
    auto stats = frames.read(true);
    assert(stats.fps == 170 && stats.low == 20 && std::abs(stats.ms - 600. / 102) < .001);
    Capture capture;
    capture.select(121);
    capture.parse("Application,ProcessID,SwapChainAddress,TimeInSeconds,MsBetweenPresents", 0);
    capture.parse("game.exe,121,A,1.000,0", 10);
    capture.parse("other.exe,42,A,1.001,1", 10);
    capture.parse("game.exe,121,A,1.010,10", 20);
    assert(capture.poll(20, true).fps == 100);
    capture.select(42);
    assert(!capture.poll(30, false).fps);
    auto legacy = fs::temp_directory_path() / (L"neko-config-test-" + std::to_wstring(GetCurrentProcessId()));
    saveFile(legacy, R"({"size":24,"corner":2,"games":false,"color":"Rose"})");
    auto settings = loadConfig(legacy);
    fs::remove(legacy);
    assert(settings["size"] == 24 && settings["corner"] == 2 && !settings["games"] &&
           settings["color"] == "Rose");
    assert(settings["profiles"].empty() && settings["metrics"] == 0);
    if (argc == 3) {
        std::ifstream manifest(argv[1]), input(argv[2], std::ios::binary);
        auto metadata = Json::parse(manifest);
        verify(metadata);
        string image((std::istreambuf_iterator<char>(input)), {});
        assert(checksum(image) == metadata["sha256"].get<string>());
        metadata["version"] = "99.0.0";
        bool rejected = false;
        try {
            verify(metadata);
        } catch (const std::runtime_error &) {
            rejected = true;
        }
        assert(rejected);
    }
    if (argc == 2 && string(argv[1]) == "--live") {
        auto release = downloadUpdate(true);
        assert(release.tag == version);
        std::cout << "Verified live version " << release.tag << " and " << release.data.size() << " bytes.\n";
    }
    std::cout << "Native Neko FPS tests passed.\n";
}
