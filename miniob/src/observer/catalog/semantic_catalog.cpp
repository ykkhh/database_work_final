#include "catalog/semantic_catalog.h"

#include <cerrno>
#include <climits>
#include <fcntl.h>
#include <fstream>
#include <mutex>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include "json/json.h"
#include "sql/semantic/semantic_client.h"

namespace {
std::mutex catalog_mutex;
constexpr size_t MAX_DEFINITIONS = 256;
constexpr size_t MAX_CATALOG_BYTES = 1024 * 1024;

bool valid_name(const string &name)
{
  if (name.empty() || name.size() > 64) return false;
  auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
  if (!alpha(name[0])) return false;
  for (char c : name) if (!alpha(c) && !(c >= '0' && c <= '9')) return false;
  return true;
}

string canonical_name(string name)
{
  for (char &c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return name;
}

RC read_catalog(const string &path, vector<SemanticDefinition> &definitions)
{
  definitions.clear();
  const string file = path + "/semantic_definitions.json";
  struct stat info {};
  if (::stat(file.c_str(), &info) != 0) return errno == ENOENT ? RC::SUCCESS : RC::IOERR_READ;
  if (!S_ISREG(info.st_mode) || info.st_size < 1 || info.st_size > MAX_CATALOG_BYTES) {
    return RC::SEMANTIC_CATALOG_CORRUPT;
  }
  std::ifstream input(file);
  Json::CharReaderBuilder reader;
  reader["rejectDupKeys"] = true;
  reader["failIfExtra"] = true;
  Json::Value root;
  string errors;
  if (!input || !Json::parseFromStream(reader, input, &root, &errors) || !root.isObject() ||
      !root["format"].isInt() || root["format"].asInt() != 1 || !root["definitions"].isArray() ||
      root["definitions"].size() > MAX_DEFINITIONS) return RC::SEMANTIC_CATALOG_CORRUPT;
  std::set<string> seen;
  for (const auto &row : root["definitions"]) {
    if (!row.isObject() || !row["name"].isString() || !row["version"].isInt() ||
        !row["rule"].isString() || !row["positive_example"].isString() ||
        !row["negative_example"].isString() || !row["published"].isBool()) return RC::SEMANTIC_CATALOG_CORRUPT;
    SemanticDefinition definition{row["name"].asString(), row["version"].asInt(), row["rule"].asString(),
        row["positive_example"].asString(), row["negative_example"].asString(), row["published"].asBool()};
    if (SemanticCatalog::validate(definition) != RC::SUCCESS || definition.name != canonical_name(definition.name) ||
        !seen.insert(definition.reference()).second) return RC::SEMANTIC_CATALOG_CORRUPT;
    definitions.push_back(std::move(definition));
  }
  return RC::SUCCESS;
}

RC write_catalog(const string &path, const vector<SemanticDefinition> &definitions)
{
  Json::Value root(Json::objectValue);
  root["format"] = 1;
  root["definitions"] = Json::Value(Json::arrayValue);
  for (const auto &definition : definitions) {
    Json::Value row(Json::objectValue);
    row["name"] = definition.name;
    row["version"] = definition.version;
    row["rule"] = definition.rule;
    row["positive_example"] = definition.positive_example;
    row["negative_example"] = definition.negative_example;
    row["published"] = definition.published;
    root["definitions"].append(std::move(row));
  }
  Json::StreamWriterBuilder writer;
  writer["indentation"] = "  ";
  const string content = Json::writeString(writer, root);
  if (content.size() > MAX_CATALOG_BYTES) return RC::IOERR_TOO_LONG;
  const string destination = path + "/semantic_definitions.json";
  string temporary = destination + ".XXXXXX";
  int fd = ::mkstemp(temporary.data());
  if (fd < 0) return RC::IOERR_OPEN;
  RC rc = RC::SUCCESS;
  size_t offset = 0;
  while (offset < content.size()) {
    const ssize_t written = ::write(fd, content.data() + offset, content.size() - offset);
    if (written < 0 && errno == EINTR) continue;
    if (written <= 0) { rc = RC::IOERR_WRITE; break; }
    offset += written;
  }
  if (rc == RC::SUCCESS && ::fsync(fd) != 0) rc = RC::IOERR_SYNC;
  if (::close(fd) != 0 && rc == RC::SUCCESS) rc = RC::IOERR_CLOSE;
  if (rc == RC::SUCCESS && ::rename(temporary.c_str(), destination.c_str()) != 0) rc = RC::IOERR_WRITE;
  if (rc != RC::SUCCESS) ::unlink(temporary.c_str());
  // No mutable in-memory catalog: future binders always read the committed file.
  return rc;
}
}  // namespace

string SemanticDefinition::expanded_rule() const
{
  return "[Predicate " + reference() + "]\nRule: " + rule + "\nPositive example: " + positive_example +
      "\nNegative example: " + negative_example;
}

RC SemanticCatalog::validate(const SemanticDefinition &definition)
{
  auto nonempty = [](const string &value) { return value.find_first_not_of(" \t\r\n") != string::npos; };
  if (!valid_name(definition.name) || definition.version <= 0 || !nonempty(definition.rule) ||
      !nonempty(definition.positive_example) || !nonempty(definition.negative_example) ||
      definition.rule.find('\0') != string::npos || definition.positive_example.find('\0') != string::npos ||
      definition.negative_example.find('\0') != string::npos ||
      definition.expanded_rule().size() > SEMANTIC_MAX_RULE_BYTES) return RC::INVALID_ARGUMENT;
  return RC::SUCCESS;
}

RC SemanticCatalog::create(const string &path, const SemanticDefinition &definition)
{
  RC rc = validate(definition);
  if (rc != RC::SUCCESS) return rc;
  std::lock_guard<std::mutex> lock(catalog_mutex);
  vector<SemanticDefinition> definitions;
  if ((rc = read_catalog(path, definitions)) != RC::SUCCESS) return rc;
  SemanticDefinition normalized = definition;
  normalized.name = canonical_name(normalized.name);
  for (const auto &existing : definitions) {
    if (existing.reference() == normalized.reference()) return RC::SEMANTIC_DEFINITION_EXISTS;
  }
  if (definitions.size() >= MAX_DEFINITIONS) return RC::IOERR_TOO_LONG;
  definitions.push_back(std::move(normalized));
  return write_catalog(path, definitions);
}

RC SemanticCatalog::publish(const string &path, const string &name, int version)
{
  if (!valid_name(name) || version <= 0) return RC::INVALID_ARGUMENT;
  std::lock_guard<std::mutex> lock(catalog_mutex);
  vector<SemanticDefinition> definitions;
  RC rc = read_catalog(path, definitions);
  if (rc != RC::SUCCESS) return rc;
  for (auto &definition : definitions) {
    if (definition.name == canonical_name(name) && definition.version == version) {
      if (definition.published) return RC::SUCCESS;
      definition.published = true;
      return write_catalog(path, definitions);
    }
  }
  return RC::SEMANTIC_DEFINITION_NOT_FOUND;
}

RC SemanticCatalog::list(const string &path, vector<SemanticDefinition> &definitions)
{
  std::lock_guard<std::mutex> lock(catalog_mutex);
  return read_catalog(path, definitions);
}

RC SemanticCatalog::resolve(const string &path, const string &reference, SemanticDefinition &definition)
{
  const size_t colon = reference.find(':');
  if (reference.empty() || reference[0] != '@' || colon == string::npos || colon + 1 == reference.size()) {
    return RC::SEMANTIC_VERSION_REQUIRED;
  }
  const string name = canonical_name(reference.substr(1, colon - 1));
  if (!valid_name(name)) return RC::INVALID_ARGUMENT;
  int version = 0;
  for (size_t i = colon + 1; i < reference.size(); ++i) {
    char c = reference[i];
    if (c < '0' || c > '9' || version > (INT_MAX - (c - '0')) / 10) return RC::SEMANTIC_VERSION_REQUIRED;
    version = version * 10 + c - '0';
  }
  if (version <= 0) return RC::SEMANTIC_VERSION_REQUIRED;
  std::lock_guard<std::mutex> lock(catalog_mutex);
  vector<SemanticDefinition> definitions;
  RC rc = read_catalog(path, definitions);
  if (rc != RC::SUCCESS) return rc;
  for (const auto &candidate : definitions) {
    if (candidate.name == name && candidate.version == version) {
      if (!candidate.published) return RC::SEMANTIC_DEFINITION_UNPUBLISHED;
      definition = candidate;
      return RC::SUCCESS;
    }
  }
  return RC::SEMANTIC_DEFINITION_NOT_FOUND;
}
