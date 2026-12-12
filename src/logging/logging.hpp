#pragma once
#include <iostream>
#include <string>

namespace logging{
    /*
    * Legacy logging, kept for the old backend until it is replaced.
    * Writes the message at the debug level of ec::log (see logging/log.hpp);
    * use ec::log directly in new code.
    */
    void log(const std::string& message);
}
