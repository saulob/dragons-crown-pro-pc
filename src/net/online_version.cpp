#include "net/online_version.h"

#include <fstream>

#ifndef DCP_PORT_VERSION
#error "DCP_PORT_VERSION comes from the CMake project VERSION"
#endif

namespace dcp::net {
#if !defined(_WIN32) && !defined(__ANDROID__)
namespace {

std::string FirstLine(const char* path) {
    std::ifstream in(path);
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
}

} // namespace
#endif

namespace {

// Packaging reads this text from the executable (tools/_common.ps1, tools/package-linux.sh): the version the lobby is told
// comes from it, so the check sees exactly what hello_body sends.
constexpr char kPortVersionPrefix[] = "DCP_PORT_VERSION=";
constexpr char kPortVersionMarker[] = "DCP_PORT_VERSION=" DCP_PORT_VERSION;

} // namespace

bool online_compatible(int remote_protocol) { return remote_protocol == kOnlineProtocolVersion; }

const std::string& port_version() {
    static const std::string version = [] {
        // Read through a volatile pointer so the compiler cannot fold the text into code and drop the marker.
        const char* volatile marker = kPortVersionMarker;
        return std::string(marker + sizeof(kPortVersionPrefix) - 1);
    }();
    return version;
}

std::string platform_name(bool windows, const std::string& dmi_vendor, const std::string& dmi_product) {
    if (windows) return "Windows";
    if (dmi_vendor == "Valve" && (dmi_product == "Jupiter" || dmi_product == "Galileo")) return "Steam Deck";
    return "Linux";
}

const std::string& host_platform() {
#ifdef _WIN32
    static const std::string platform = platform_name(true, "", "");
#elif defined(__ANDROID__)
    static const std::string platform = "Android"; // one of the lobby's platform categories
#else
    static const std::string platform =
        platform_name(false, FirstLine("/sys/class/dmi/id/sys_vendor"), FirstLine("/sys/class/dmi/id/product_name"));
#endif
    return platform;
}

std::string system_type_text(const std::string& platform, const std::string& version) {
    return version.empty() ? platform : platform + " \xC2\xB7 v" + version;
}

} // namespace dcp::net
