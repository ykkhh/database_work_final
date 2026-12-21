#include <filesystem>
#include <fstream>
#include <unistd.h>
#include "gtest/gtest.h"
#include "catalog/semantic_catalog.h"

class SemanticCatalogTest : public ::testing::Test
{
protected:
  void SetUp() override
  {
    char path[] = "/tmp/miniob-semantic-catalog-XXXXXX";
    char *created = ::mkdtemp(path);
    ASSERT_NE(nullptr, created);
    directory = created;
  }
  void TearDown() override { std::filesystem::remove_all(directory); }
  string directory;
  SemanticDefinition sample{"delivery", 1, "Delivery is late", "Arrived after the party", "Arrived on time", false};
};

TEST_F(SemanticCatalogTest, ImmutableVersionAndPublication)
{
  ASSERT_EQ(RC::SUCCESS, SemanticCatalog::create(directory, sample));
  ASSERT_EQ(RC::SEMANTIC_DEFINITION_EXISTS, SemanticCatalog::create(directory, sample));
  SemanticDefinition resolved;
  ASSERT_EQ(RC::SEMANTIC_DEFINITION_UNPUBLISHED, SemanticCatalog::resolve(directory, "@delivery:1", resolved));
  ASSERT_EQ(RC::SEMANTIC_VERSION_REQUIRED, SemanticCatalog::resolve(directory, "@delivery", resolved));
  ASSERT_EQ(RC::SEMANTIC_VERSION_REQUIRED, SemanticCatalog::resolve(directory, "@delivery:2147483648", resolved));
  ASSERT_EQ(RC::SUCCESS, SemanticCatalog::publish(directory, "DELIVERY", 1));
  ASSERT_EQ(RC::SUCCESS, SemanticCatalog::resolve(directory, "@Delivery:1", resolved));
  EXPECT_EQ(sample.rule, resolved.rule);
  EXPECT_EQ("@delivery:1", resolved.reference());
  EXPECT_NE(string::npos, resolved.expanded_rule().find(sample.negative_example));
  sample.version = 2;
  sample.rule = "A different meaning";
  sample.published = true;
  ASSERT_EQ(RC::SUCCESS, SemanticCatalog::create(directory, sample));
  SemanticDefinition second;
  ASSERT_EQ(RC::SUCCESS, SemanticCatalog::resolve(directory, "@delivery:2", second));
  EXPECT_NE(resolved.expanded_rule(), second.expanded_rule());
  vector<SemanticDefinition> rows;
  ASSERT_EQ(RC::SUCCESS, SemanticCatalog::list(directory, rows));
  EXPECT_EQ(2U, rows.size());
}

TEST_F(SemanticCatalogTest, FailedWriteDoesNotCreateDefinition)
{
  ASSERT_EQ(RC::IOERR_OPEN, SemanticCatalog::create(directory + "/missing", sample));
  vector<SemanticDefinition> rows;
  ASSERT_EQ(RC::SUCCESS, SemanticCatalog::list(directory, rows));
  EXPECT_TRUE(rows.empty());
}

TEST_F(SemanticCatalogTest, RejectsCorruptionWithoutOverwriting)
{
  const auto path = directory + "/semantic_definitions.json";
  { std::ofstream file(path); file << "{invalid"; }
  vector<SemanticDefinition> rows;
  ASSERT_EQ(RC::SEMANTIC_CATALOG_CORRUPT, SemanticCatalog::list(directory, rows));
  ASSERT_EQ(RC::SEMANTIC_CATALOG_CORRUPT, SemanticCatalog::create(directory, sample));
  ASSERT_EQ(RC::SEMANTIC_CATALOG_CORRUPT, SemanticCatalog::publish(directory, "delivery", 1));
  std::ifstream input(path);
  string saved;
  input >> saved;
  EXPECT_EQ("{invalid", saved);
}

TEST_F(SemanticCatalogTest, BoundsNamesAndExpandedUtf8Rule)
{
  auto invalid = sample;
  invalid.name = "../escape";
  EXPECT_EQ(RC::INVALID_ARGUMENT, SemanticCatalog::create(directory, invalid));
  invalid = sample;
  invalid.rule = string(1024, 'r');
  EXPECT_EQ(RC::INVALID_ARGUMENT, SemanticCatalog::validate(invalid));
  invalid = sample;
  invalid.positive_example = "   ";
  EXPECT_EQ(RC::INVALID_ARGUMENT, SemanticCatalog::validate(invalid));
  invalid = sample;
  invalid.negative_example = string("a\0b", 3);
  EXPECT_EQ(RC::INVALID_ARGUMENT, SemanticCatalog::validate(invalid));
  invalid = sample;
  invalid.version = 0;
  EXPECT_EQ(RC::INVALID_ARGUMENT, SemanticCatalog::validate(invalid));
}
