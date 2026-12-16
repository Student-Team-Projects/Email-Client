#include "mailbox.h"

#include <iostream>
#include <string>
#include <fstream>
#include <vector>
#include <algorithm>

#include <vmime/vmime.hpp>

#include "account.h"
#include "html_parser.h"
#include "certificate.h"
#include "logging/logging.hpp"

Mailbox::Mailbox(Account account)
  : account(account) {}

bool Mailbox::send(const MessageToSend &message) noexcept
{
  logging::log("mailbox_send");
  try {
    vmime::addressList to;
    to.appendAddress(vmime::make_shared<vmime::mailbox>(message.recipient));

    vmime::messageBuilder mb;
    mb.setExpeditor(vmime::mailbox(account.username));
    mb.setRecipients(to);
    mb.setSubject(vmime::text(message.subject, "utf-8"));
    mb.getTextPart()->setText(vmime::make_shared<vmime::stringContentHandler>(message.body));
    mb.getTextPart()->setCharset(vmime::charset("utf-8"));

    vmime::utility::url url(account.smtpHost);
    vmime::shared_ptr<vmime::net::session> session = vmime::net::session::create();

    vmime::shared_ptr<vmime::net::transport> transport = session->getTransport(url);
    setupTls(transport);

    transport->setProperty("options.need-authentication", true);
    transport->setProperty("auth.username", account.username);
    transport->setProperty("auth.password", account.password);

    transport->connect();
    transport->send(mb.construct());
    transport->disconnect();
    return true;
  }
  catch (vmime::exception& e) {
    logging::log("Error sending email: " + (std::string)e.what());
    return false;
  }
  catch (std::exception& e) {
    logging::log("General error: " + (std::string)e.what());
    return false;
  }
}
