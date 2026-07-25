#pragma once

#include "models/types.hpp"
#include "service/indicator_service.hpp"

#include <memory>
#include <string>

namespace featac {

class ApiServer {
public:
    explicit ApiServer(std::shared_ptr<IndicatorService> service,
                       const ServiceConfig& config);

    void run();

private:
    std::shared_ptr<IndicatorService> service_;
    ServiceConfig config_;
};

}  // namespace featac
