#pragma once

#include <string>
#include <vector>

#include "account.h"
#include "mail_types.h"

// Sending mail over SMTP. Receiving goes through ec::service::MailService.
class Mailbox {
public:
  Mailbox(Account account);
  // Returns false if the message could not be sent (details go to the log)
  bool send(const MessageToSend& message) noexcept;
private:
  Account account;
};
