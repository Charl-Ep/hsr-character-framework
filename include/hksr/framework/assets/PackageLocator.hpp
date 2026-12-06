#pragma once
#include <string>

namespace hksr::framework {
// Stable source values only. The successful worker read supplies an absolute
// canonical UTF-8 manifest path; no runtime handles or package contents persist.
struct PackageLocator {
    std::string descriptor_file;
    std::string expected_package_id;
};
}
