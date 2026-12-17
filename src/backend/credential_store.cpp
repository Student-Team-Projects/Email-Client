#include "credential_store.h"

#include <libsecret/secret.h>
#include <stdexcept>

namespace {
const SecretSchema account_schema = {
	"com.email_client.Account",
	SECRET_SCHEMA_NONE,
	{
		{ "username", SECRET_SCHEMA_ATTRIBUTE_STRING },
		{ "imapHost", SECRET_SCHEMA_ATTRIBUTE_STRING },
		{ nullptr, static_cast<SecretSchemaAttributeType>(0) },
	},
	0,
	nullptr,
	nullptr,
	nullptr,
	nullptr,
	nullptr,
	nullptr,
	nullptr,
};
}

void credential_store::store(const std::string& username,
							 const std::string& imap_host,
							 const std::string& password) {
	GError* error = nullptr;
	const std::string label = "Email Client: " + username;
	const gboolean stored = secret_password_store_sync(
		&account_schema, SECRET_COLLECTION_DEFAULT, label.c_str(), password.c_str(),
		nullptr, &error,
		"username", username.c_str(),
		"imapHost", imap_host.c_str(),
		nullptr);

	if (!stored) {
		const std::string message = error ? error->message : "unknown keyring error";
		if (error) g_error_free(error);
		throw std::runtime_error("Could not save account password: " + message);
	}
	if (error) g_error_free(error);
}

std::string credential_store::lookup(const std::string& username,
									 const std::string& imap_host) {
	GError* error = nullptr;
	gchar* password = secret_password_lookup_sync(
		&account_schema, nullptr, &error,
		"username", username.c_str(),
		"imapHost", imap_host.c_str(),
		nullptr);

	if (!password) {
		const std::string message = error ? error->message : "credential not found";
		if (error) g_error_free(error);
		throw std::runtime_error("Could not retrieve account password: " + message);
	}

	std::string result(password);
	secret_password_free(password);
	if (error) g_error_free(error);
	return result;
}

void credential_store::remove(const std::string& username,
							  const std::string& imap_host) {
	GError* error = nullptr;
	secret_password_clear_sync(
		&account_schema, nullptr, &error,
		"username", username.c_str(),
		"imapHost", imap_host.c_str(),
		nullptr);

	if (error) {
		const std::string message = error->message;
		g_error_free(error);
		throw std::runtime_error("Could not remove account password: " + message);
	}
}
