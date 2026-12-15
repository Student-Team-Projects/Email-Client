#pragma once

#include <string>
#include <vector>

#include "account.h"
#include "mail_types.h"

class Mailbox {
public:
  Mailbox(Account account);
  // Returns false if the message could not be sent (details go to the log)
  bool send(const MessageToSend& message) noexcept;
  void synchronize() noexcept;
  std::vector<Folder> get_email_headers() noexcept;
  EmailBodyData get_email_body(const std::string& uid, const std::string& folder_path) noexcept;
private:
  Account account;
};
