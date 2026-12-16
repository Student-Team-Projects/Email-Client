#pragma once

#include "backend/account.h"
#include "nlohmann/json.hpp"


inline Account accountFromJson(const nlohmann::json& json) {
    Account account;
    account.username = json["username"];
    account.smtpHost = json["smtpHost"];
    account.imapHost = json["imapHost"];
    return account;
}
inline nlohmann::json accountToJson(const Account& account) {
    nlohmann::json json = {
        {"username", account.username},
        {"smtpHost", account.smtpHost},
        {"imapHost", account.imapHost},
    };

    return json;
}
