#include "app.hpp"
#include "core/paths.hpp"
#include "frontend/app_frontend.hpp"
#include "logging/log.hpp"

namespace {

// Logs go to $XDG_STATE_HOME/email_client/email_client.log, at the level from
// EMAIL_CLIENT_LOG. Without a usable state directory the client runs without logs.
void init_logging() {
    const auto level = ec::log::level_from_environment();
    if (level == ec::log::Level::Off) {
        return;
    }
    const auto paths = ec::Paths::from_environment();
    if (!paths.ensure_exist()) {
        return;
    }
    if (ec::log::init(paths.state_dir / "email_client.log", level)) {
        ec::log::info("email_client started");
    }
}

}  // namespace

int main(){
    init_logging();
    Application app;
    auto frontend = std::make_unique<Application_frontend>(app);
    app.run(std::move(frontend));
    ec::log::info("email_client exiting");
    ec::log::shutdown();
    return 0;
}
