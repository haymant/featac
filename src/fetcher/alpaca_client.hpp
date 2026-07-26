#pragma once

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <httplib.h>

#include "models/types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace featac {

class AlpacaClient {
public:
    AlpacaClient();
    std::vector<OHLCVBar> fetch(const std::string& symbol,
                                const std::string& interval,
                                const std::string& from,
                                const std::string& to);

private:
    std::unique_ptr<httplib::Client> client_;
    std::string map_interval(const std::string& interval) const;
};

}  // namespace featac
