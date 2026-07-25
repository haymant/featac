#pragma once

#include "models/types.hpp"

#include <string>
#include <vector>

namespace featac {

class YahooClient {
public:
    std::vector<OHLCVBar> fetch(const std::string& symbol,
                                const std::string& interval,
                                const std::string& from,
                                const std::string& to) const;
};

}  // namespace featac
