#pragma once

constexpr wchar_t kServiceName[] = L"NekoFPSService";
constexpr wchar_t kServiceDisplayName[] = L"Neko FPS Capture Service";
constexpr wchar_t kServiceDesc[] =
    L"Streams local game presentation timing from PresentMon to Neko FPS without requiring admin prompts.";
constexpr wchar_t kCapturePipeName[] = L"\\\\.\\pipe\\NekoFPS.Capture";
constexpr wchar_t kServicePipeSddl[] = L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;AU)";
constexpr wchar_t kServiceDaclSddl[] =
    L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;LCRP;;;AU)";
