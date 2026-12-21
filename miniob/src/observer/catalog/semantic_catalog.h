#pragma once

#include "common/lang/string.h"
#include "common/lang/vector.h"
#include "common/sys/rc.h"

// Immutable, database-scoped predicate definitions. This is a predicate catalog,
// not an aggregate metric catalog. DDL is autocommitted, like table metadata DDL.
struct SemanticDefinition
{
  string name;
  int version = 0;
  string rule;
  string positive_example;
  string negative_example;
  bool published = false;

  string reference() const { return "@" + name + ":" + std::to_string(version); }
  string expanded_rule() const;
};

class SemanticCatalog
{
public:
  static RC create(const string &database_path, const SemanticDefinition &definition);
  static RC publish(const string &database_path, const string &name, int version);
  static RC list(const string &database_path, vector<SemanticDefinition> &definitions);
  // A leading @ reserves catalog syntax; explicit positive versions are required.
  static RC resolve(const string &database_path, const string &reference, SemanticDefinition &definition);
  static RC validate(const SemanticDefinition &definition);
};
