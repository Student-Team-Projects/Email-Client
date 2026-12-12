#include "logging.hpp"

#include "logging/log.hpp"

void logging::log(const std::string& message) {
    ec::log::debug("{}", message);
}
