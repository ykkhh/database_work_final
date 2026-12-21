
%{

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/log/log.h"
#include "common/lang/string.h"
#include "sql/parser/parse_defs.h"
#include "storage/record/lob_handler.h"
#include "sql/expr/subquery_expr.h"
#include "sql/expr/semantic_match_expr.h"
#include "sql/parser/yacc_sql.hpp"
#include "sql/parser/lex_sql.h"
#include "sql/expr/expression.h"

using namespace std;

string token_name(const char *sql_string, YYLTYPE *llocp)
{
  return string(sql_string + llocp->first_column, llocp->last_column - llocp->first_column + 1);
}

int yyerror(YYLTYPE *llocp, const char *sql_string, ParsedSqlResult *sql_result, yyscan_t scanner, const char *msg)
{
  unique_ptr<ParsedSqlNode> error_sql_node = make_unique<ParsedSqlNode>(SCF_ERROR);
  error_sql_node->error.error_msg = msg;
  error_sql_node->error.line = llocp->first_line;
  error_sql_node->error.column = llocp->first_column;
  sql_result->add_sql_node(std::move(error_sql_node));
  return 0;
}

ArithmeticExpr *create_arithmetic_expression(ArithmeticExpr::Type type,
                                             Expression *left,
                                             Expression *right,
                                             const char *sql_string,
                                             YYLTYPE *llocp)
{
  ArithmeticExpr *expr = new ArithmeticExpr(type, left, right);
  expr->set_name(token_name(sql_string, llocp));
  return expr;
}

UnboundAggregateExpr *create_aggregate_expression(const char *aggregate_name,
                                           Expression *child,
                                           const char *sql_string,
                                           YYLTYPE *llocp)
{
  UnboundAggregateExpr *expr = new UnboundAggregateExpr(aggregate_name, child);
  expr->set_name(token_name(sql_string, llocp));
  return expr;
}

%}

%define api.pure full
%define parse.error verbose
/** 启用位置标识 **/
%locations
%lex-param { yyscan_t scanner }
/** 这些定义了在yyparse函数中的参数 **/
%parse-param { const char * sql_string }
%parse-param { ParsedSqlResult * sql_result }
%parse-param { void * scanner }

//标识tokens
%token  SEMICOLON
        BY
        CREATE
        DROP
        GROUP
        TABLE
        TABLES
        VIEW
        INDEX
        CALC
        SELECT
        DESC
        SHOW
        SYNC
        INSERT
        DELETE
        UPDATE
        LBRACE
        RBRACE
        COMMA
        TRX_BEGIN
        TRX_COMMIT
        TRX_ROLLBACK
        VACUUM
        INT_T
        DATE_T
        TEXT_T
        NULL_T
        NULLABLE_T
        UNIQUE
        OR
        AS
        INNER
        JOIN
        HAVING
        ORDER
        ASC
        LIMIT
        IN
        EXISTS
        NOT
        IS
        STRING_T
        FLOAT_T
        VECTOR_T
        HELP
        EXIT
        DOT //QUOTE
        INTO
        VALUES
        FROM
        WHERE
        AND
        SET
        ON
        LOAD
        DATA
        INFILE
        EXPLAIN
        STORAGE
        FORMAT
        PRIMARY
        KEY
        ANALYZE
        FIELDS
        TERMINATED
        ENCLOSED
        EQ
        LT
        GT
        LE
        GE
        NE

/** union 中定义各种数据类型，真实生成的代码也是union类型，所以不能有非POD类型的数据 **/
%union {
  ParsedSqlNode *                            sql_node;
  Value *                                    value;
  enum CompOp                                comp;
  RelAttrSqlNode *                           rel_attr;
  AttrInfoSqlNode *                          attr_info;
  Expression *                               expression;
  vector<unique_ptr<Expression>> *           expression_list;
  vector<Value> *                            value_list;
  vector<pair<string, unique_ptr<Expression>>> *update_assignments;
  vector<RelAttrSqlNode> *                   rel_attr_list;
  RelationSqlNode *                          relation;
  vector<RelationSqlNode> *                  relation_list;
  vector<OrderBySqlNode> *                   order_list;
  vector<string> *                           key_list;
  char *                                     cstring;
  int                                        number;
  float                                      floats;
}

%destructor { delete $$; } <relation>
%destructor { delete $$; } <value>
%destructor { delete $$; } <rel_attr>
%destructor { delete $$; } <attr_info> table_body
%destructor { delete $$; } <expression>
%destructor { delete $$; } <expression_list>
%destructor { delete $$; } <value_list>
%destructor { delete $$; } <update_assignments>
// %destructor { delete $$; } <rel_attr_list>
%destructor { delete $$; } <relation_list>
%destructor { delete $$; } <order_list>
%destructor { delete $$; } <key_list>

%token <number> NUMBER
%token <cstring> QUOTED_DATABASE_NAME
%token <floats> FLOAT
%token <cstring> ID DATABASE DATABASES USE CLEAR FULL ALTER COLUMN RENAME TO ADD FOREIGN REFERENCES
%token <cstring> SEMANTIC TOPK STATS VERSION POSITIVE NEGATIVE PUBLISHED DRAFT DEFINITIONS
%token <cstring> SSS
//非终结符

/** type 定义了各种解析后的结果输出的是什么类型。类型对应了 union 中的定义的成员变量名称 **/
%type <number>              type
%type <number>              nullability
%type <number>              unique_index
%type <expression>          condition
%type <value>               value
%type <value>               insert_value
%type <number>              number
%type <relation>           relation
%type <comp>                comp_op
%type <rel_attr>            rel_attr
%type <sql_node>            table_body
%type <attr_info>           attr_def
%type <value_list>          value_list
%type <update_assignments>  update_assignments
%type <expression>          where
%type <cstring>             storage_format

%type <key_list>            attr_list
%type <relation_list>       rel_list
%type <relation_list>       from_clause
%type <expression>          expression
%type <expression>          aggregate_expression
%type <expression_list>     expression_list
%type <expression_list>     group_by
%type <expression>          having
%type <order_list>          order_by
%type <order_list>          order_list
%type <number>              order_direction
%type <number>              limit
%type <expression_list>     projection_list
%type <expression>          projection
%type <cstring>             relation_alias
%type <cstring>             fields_terminated_by
%type <cstring>             enclosed_by
%type <sql_node>            calc_stmt
%type <sql_node>            select_stmt
%type <sql_node>            insert_stmt
%type <sql_node>            update_stmt
%type <sql_node>            delete_stmt
%type <sql_node>            create_table_stmt
%type <sql_node>            create_table_query
%type <sql_node>            drop_table_stmt
%type <sql_node>            analyze_table_stmt
%type <sql_node>            show_tables_stmt
%type <sql_node>            database_stmt semantic_definition_stmt
%type <number>              semantic_publication
%type <cstring>             database_name identifier
%type <sql_node>            desc_table_stmt
%type <sql_node>            create_index_stmt
%type <sql_node>            drop_index_stmt
%type <sql_node>            sync_stmt
%type <sql_node>            begin_stmt
%type <sql_node>            commit_stmt
%type <sql_node>            rollback_stmt
%type <sql_node>            vacuum_stmt
%type <sql_node>            load_data_stmt
%type <sql_node>            explain_stmt
%type <sql_node>            set_variable_stmt
%type <sql_node>            help_stmt
%type <sql_node>            exit_stmt
%type <sql_node>            command_wrapper
// commands should be a list but I use a single command instead
%type <sql_node>            commands

%left OR
%left AND
%left '+' '-'
%left '*' '/'
%right UMINUS
%%

commands: command_wrapper opt_semicolon  //commands or sqls. parser starts here.
  {
    unique_ptr<ParsedSqlNode> sql_node = unique_ptr<ParsedSqlNode>($1);
    sql_result->add_sql_node(std::move(sql_node));
  }
  ;

command_wrapper:
    calc_stmt
  | select_stmt
  | insert_stmt
  | update_stmt
  | delete_stmt
  | create_table_stmt
  | drop_table_stmt
  | analyze_table_stmt
  | show_tables_stmt
  | database_stmt
  | semantic_definition_stmt
  | desc_table_stmt
  | create_index_stmt
  | drop_index_stmt
  | sync_stmt
  | begin_stmt
  | commit_stmt
  | rollback_stmt
  | vacuum_stmt
  | load_data_stmt
  | explain_stmt
  | set_variable_stmt
  | help_stmt
  | exit_stmt
    ;

exit_stmt:      
    EXIT {
      (void)yynerrs;  // 这么写为了消除yynerrs未使用的告警。如果你有更好的方法欢迎提PR
      $$ = new ParsedSqlNode(SCF_EXIT);
    };

help_stmt:
    HELP {
      $$ = new ParsedSqlNode(SCF_HELP);
    };

sync_stmt:
    SYNC {
      $$ = new ParsedSqlNode(SCF_SYNC);
    }
    ;

begin_stmt:
    TRX_BEGIN  {
      $$ = new ParsedSqlNode(SCF_BEGIN);
    }
    ;

commit_stmt:
    TRX_COMMIT {
      $$ = new ParsedSqlNode(SCF_COMMIT);
    }
    ;

rollback_stmt:
    TRX_ROLLBACK  {
      $$ = new ParsedSqlNode(SCF_ROLLBACK);
    }
    ;

vacuum_stmt:
    VACUUM {
      $$ = new ParsedSqlNode(SCF_VACUUM);
    }
    ;

drop_table_stmt:    /*drop table 语句的语法解析树*/
    DROP TABLE identifier {
      $$ = new ParsedSqlNode(SCF_DROP_TABLE);
      $$->drop_table.relation_name = $3;
    };

analyze_table_stmt:  /* analyze table 语法的语法解析树*/
    ANALYZE TABLE identifier {
      $$ = new ParsedSqlNode(SCF_ANALYZE_TABLE);
      $$->analyze_table.relation_name = $3;
    }
    ;

database_stmt:
    CREATE DATABASE database_name {
      $$ = new ParsedSqlNode(SCF_CREATE_DATABASE);
      $$->database_name = $3;
    }
    | DROP DATABASE database_name {
      $$ = new ParsedSqlNode(SCF_DROP_DATABASE);
      $$->database_name = $3;
    }
    | CLEAR DATABASE {
      $$ = new ParsedSqlNode(SCF_CLEAR_DATABASE);
    }
    | SHOW DATABASES {
      $$ = new ParsedSqlNode(SCF_SHOW_DATABASES);
    }
    | USE database_name {
      $$ = new ParsedSqlNode(SCF_USE_DATABASE);
      $$->database_name = $2;
    }
    ;

// 保留现有表名、列名中可以使用的标识符。
identifier:
    ID { $$ = $1; }
    | DATABASE { $$ = $1; }
    | DATABASES { $$ = $1; }
    | USE { $$ = $1; }
    | CLEAR { $$ = $1; }
    | FULL { $$ = $1; }
    | ALTER { $$ = $1; }
    | COLUMN { $$ = $1; }
    | TO { $$ = $1; }
    | RENAME { $$ = $1; }
    | ADD { $$ = $1; }
    | FOREIGN { $$ = $1; }
    | REFERENCES { $$ = $1; }
    | TOPK { $$ = $1; }
    | STATS { $$ = $1; }
    | SEMANTIC { $$ = $1; }
    | VERSION { $$ = $1; }
    | POSITIVE { $$ = $1; }
    | NEGATIVE { $$ = $1; }
    | PUBLISHED { $$ = $1; }
    | DRAFT { $$ = $1; }
    | DEFINITIONS { $$ = $1; }
    ;

database_name:
    identifier { $$ = $1; }
    | QUOTED_DATABASE_NAME { $$ = $1; }
    ;

semantic_publication:
    PUBLISHED { $$ = 1; }
    | DRAFT { $$ = 0; }
    ;

semantic_definition_stmt:
    CREATE SEMANTIC identifier VERSION NUMBER AS SSS POSITIVE SSS NEGATIVE SSS semantic_publication {
      string version_text = token_name(sql_string, &@5);
      size_t first_digit = version_text.find_first_not_of('0');
      if ($5 <= 0 || first_digit == string::npos || version_text.substr(first_digit) != std::to_string($5)) {
        yyerror(&@5, sql_string, sql_result, scanner, "Semantic version must be an integer from 1 to 2147483647");
        YYERROR;
      }
      $$ = new ParsedSqlNode(SCF_CREATE_SEMANTIC);
      $$->semantic_definition.name = $3;
      $$->semantic_definition.version = $5;
      $$->semantic_definition.rule = string($7 + 1, strlen($7) - 2);
      $$->semantic_definition.positive_example = string($9 + 1, strlen($9) - 2);
      $$->semantic_definition.negative_example = string($11 + 1, strlen($11) - 2);
      $$->semantic_definition.published = $12 != 0;
    }
    | ALTER SEMANTIC identifier VERSION NUMBER PUBLISHED {
      string version_text = token_name(sql_string, &@5);
      size_t first_digit = version_text.find_first_not_of('0');
      if ($5 <= 0 || first_digit == string::npos || version_text.substr(first_digit) != std::to_string($5)) {
        yyerror(&@5, sql_string, sql_result, scanner, "Semantic version must be an integer from 1 to 2147483647");
        YYERROR;
      }
      $$ = new ParsedSqlNode(SCF_PUBLISH_SEMANTIC);
      $$->semantic_definition.name = $3;
      $$->semantic_definition.version = $5;
    }
    | SHOW SEMANTIC DEFINITIONS {
      $$ = new ParsedSqlNode(SCF_SHOW_SEMANTIC_DEFINITIONS);
    }
    ;

show_tables_stmt:
    SHOW TABLES {
      $$ = new ParsedSqlNode(SCF_SHOW_TABLES);
    }
    | SHOW TOPK STATS { $$ = new ParsedSqlNode(SCF_SHOW_TOPK_STATS); }
    | SHOW SEMANTIC STATS { $$ = new ParsedSqlNode(SCF_SHOW_SEMANTIC_STATS); }
    ;

desc_table_stmt:
    DESC identifier  {
      $$ = new ParsedSqlNode(SCF_DESC_TABLE);
      $$->desc_table.relation_name = $2;
    }
    | DESC identifier FULL {
      $$ = new ParsedSqlNode(SCF_DESC_TABLE);
      $$->desc_table.relation_name = $2;
      $$->desc_table.full = true;
    }
    ;

create_index_stmt:    /*create index 语句的语法解析树*/
    CREATE unique_index INDEX identifier ON identifier LBRACE attr_list RBRACE
    {
      $$ = new ParsedSqlNode(SCF_CREATE_INDEX);
      CreateIndexSqlNode &create_index = $$->create_index;
      create_index.index_name = $4;
      create_index.relation_name = $6;
      create_index.attribute_names.swap(*$8);
      create_index.unique = $2;
      delete $8;
    }
    ;
unique_index:
    %empty { $$ = false; }
    | UNIQUE { $$ = true; }
    ;

drop_index_stmt:      /*drop index 语句的语法解析树*/
    DROP INDEX identifier ON identifier
    {
      $$ = new ParsedSqlNode(SCF_DROP_INDEX);
      $$->drop_index.index_name = $3;
      $$->drop_index.relation_name = $5;
    }
    ;
create_table_stmt:    /*create table 语句的语法解析树*/
    CREATE TABLE identifier LBRACE table_body RBRACE storage_format create_table_query
    {
      $$ = $5;
      auto &table = $$->create_table;
      table.relation_name = $3;
      if ($7) table.storage_format = $7;
      if ($8) {
        table.query = make_unique<SelectSqlNode>(std::move($8->selection));
        delete $8;
      }
    }
    | ALTER TABLE identifier RENAME COLUMN identifier TO identifier {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.relation_name = $3;
      $$->create_table.alter = true;
      $$->create_table.rename = {$6, $8};
    }
    | ALTER TABLE identifier ADD FOREIGN KEY LBRACE identifier RBRACE REFERENCES identifier LBRACE identifier RBRACE {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.relation_name = $3;
      $$->create_table.alter = true;
      $$->create_table.foreign_keys.push_back({$8, $11, $13});
    }
    | ALTER TABLE identifier DROP FOREIGN KEY LBRACE identifier RBRACE {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.relation_name = $3;
      $$->create_table.alter = true;
      $$->create_table.drop_foreign_key = true;
      $$->create_table.foreign_keys.push_back({$8, "", ""});
    }
    | ALTER TABLE identifier DROP FOREIGN KEY LBRACE identifier RBRACE REFERENCES identifier LBRACE identifier RBRACE {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.relation_name = $3;
      $$->create_table.alter = true;
      $$->create_table.drop_foreign_key = true;
      $$->create_table.foreign_keys.push_back({$8, $11, $13});
    }
    | CREATE VIEW identifier AS select_stmt
    {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.relation_name = $3;
      $$->create_table.query = make_unique<SelectSqlNode>(std::move($5->selection));
      $$->create_table.view_definition = token_name(sql_string, &@5);
      delete $5;
    }
    | CREATE VIEW identifier LBRACE attr_list RBRACE AS select_stmt
    {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.relation_name = $3;
      $$->create_table.view_columns.swap(*$5);
      $$->create_table.query = make_unique<SelectSqlNode>(std::move($8->selection));
      $$->create_table.view_definition = token_name(sql_string, &@8);
      delete $5;
      delete $8;
    }
    | CREATE TABLE identifier AS select_stmt
    {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.relation_name = $3;
      $$->create_table.query = make_unique<SelectSqlNode>(std::move($5->selection));
      delete $5;
    }
    ;
    
create_table_query:
    %empty { $$ = nullptr; }
    | AS select_stmt { $$ = $2; }
    ;
table_body:
    attr_def {
      $$ = new ParsedSqlNode(SCF_CREATE_TABLE);
      $$->create_table.attr_infos.emplace_back(*$1);
      delete $1;
    }
    | table_body COMMA attr_def {
      $$ = $1;
      $$->create_table.attr_infos.emplace_back(*$3);
      delete $3;
    }
    | table_body COMMA PRIMARY KEY LBRACE attr_list RBRACE {
      $$ = $1;
      if (!$$->create_table.primary_keys.empty()) {
        delete $6; delete $$; yyerror(&@3, sql_string, sql_result, scanner, "Multiple primary keys"); YYERROR;
      }
      $$->create_table.primary_keys.swap(*$6);
      delete $6;
    }
    | table_body COMMA FOREIGN KEY LBRACE identifier RBRACE REFERENCES identifier LBRACE identifier RBRACE {
      $$ = $1;
      $$->create_table.foreign_keys.push_back({$6, $9, $11});
    }
    ;
attr_def:
    identifier type LBRACE number RBRACE nullability
    {
      $$ = new AttrInfoSqlNode;
      $$->type = (AttrType)$2;
      $$->name = $1;
      $$->length = $4;
      $$->nullable = $6;
    }
    | identifier type nullability
    {
      $$ = new AttrInfoSqlNode;
      $$->type = (AttrType)$2;
      $$->name = $1;
      $$->length = 4;
      $$->nullable = $3;
    }
    | identifier DATE_T nullability
    {
      $$ = new AttrInfoSqlNode;
      $$->type = AttrType::DATES;
      $$->name = $1;
      $$->length = sizeof(int32_t);
      $$->nullable = $3;
    }
    | identifier TEXT_T nullability
    {
      $$ = new AttrInfoSqlNode;
      $$->type = AttrType::TEXTS;
      $$->name = $1;
      $$->length = sizeof(LobReference);
      $$->nullable = $3;
    }
    ;
nullability:
    %empty { $$ = false; }
    | NOT NULL_T { $$ = false; }
    | NULL_T { $$ = true; }
    | NULLABLE_T { $$ = true; }
    ;
number:
    NUMBER {$$ = $1;}
    ;
type:
    INT_T      { $$ = static_cast<int>(AttrType::INTS); }
    | STRING_T { $$ = static_cast<int>(AttrType::CHARS); }
    | FLOAT_T  { $$ = static_cast<int>(AttrType::FLOATS); }
    | VECTOR_T { $$ = static_cast<int>(AttrType::VECTORS); }
    ;
attr_list:
    identifier {
      $$ = new vector<string>();
      $$->push_back($1);
    }
    | identifier COMMA attr_list {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<string>;
      }

      $$->insert($$->begin(), $1);
    }
    ;

insert_stmt:        /*insert   语句的语法解析树*/
    INSERT INTO identifier VALUES LBRACE value_list RBRACE 
    {
      $$ = new ParsedSqlNode(SCF_INSERT);
      $$->insertion.relation_name = $3;
      $$->insertion.values.swap(*$6);
      delete $6;
    }
    | INSERT INTO identifier LBRACE attr_list RBRACE VALUES LBRACE value_list RBRACE
    {
      $$ = new ParsedSqlNode(SCF_INSERT);
      $$->insertion.relation_name = $3;
      $$->insertion.attribute_names.swap(*$5);
      $$->insertion.values.swap(*$9);
      delete $5;
      delete $9;
    }
    ;

value_list:
    value
    {
      $$ = new vector<Value>;
      $$->emplace_back(*$1);
      delete $1;
    }
    | value_list COMMA insert_value {
      $$ = $1;
      $$->emplace_back(*$3);
      delete $3;
    }
    ;
insert_value:
    value { $$ = $1; }
    | '-' NUMBER { $$ = new Value(-$2); }
    | '-' FLOAT { $$ = new Value(-$2); }
    ;
value:
    NULL_T {
      $$ = new Value();
      $$->set_null();
    }
    | NUMBER {
      $$ = new Value((int)$1);
      @$ = @1;
    }
    |FLOAT {
      $$ = new Value((float)$1);
      @$ = @1;
    }
    |SSS {
      char *tmp = common::substr($1,1,strlen($1)-2);
      $$ = new Value(tmp);
      free(tmp);
    }
    ;
storage_format:
    /* empty */
    {
      $$ = nullptr;
    }
    | STORAGE FORMAT EQ identifier
    {
      $$ = $4;
    }
    ;
    
delete_stmt:    /*  delete 语句的语法解析树*/
    DELETE FROM identifier where 
    {
      $$ = new ParsedSqlNode(SCF_DELETE);
      $$->deletion.relation_name = $3;
      $$->deletion.condition.reset($4);
    }
    ;
update_stmt:      /*  update 语句的语法解析树*/
    UPDATE identifier SET update_assignments where
    {
      $$ = new ParsedSqlNode(SCF_UPDATE);
      $$->update.relation_name = $2;
      $$->update.assignments.swap(*$4);
      delete $4;
      $$->update.condition.reset($5);
    }
    ;
update_assignments:
    identifier EQ expression
    {
      $$ = new vector<pair<string, unique_ptr<Expression>>>;
      $$->emplace_back($1, unique_ptr<Expression>($3));
    }
    | update_assignments COMMA identifier EQ expression
    {
      $$ = $1;
      $$->emplace_back($3, unique_ptr<Expression>($5));
    }
    ;
select_stmt:        /*  select 语句的语法解析树*/
    SELECT projection_list from_clause where group_by having order_by limit
    {
      $$ = new ParsedSqlNode(SCF_SELECT);
      if ($2 != nullptr) {
        $$->selection.expressions.swap(*$2);
        delete $2;
      }

      if ($3 != nullptr) {
        $$->selection.relations.swap(*$3);
        delete $3;
      }

      $$->selection.condition.reset($4);
      $$->selection.having.reset($6);
      if ($7 != nullptr) {
        $$->selection.order.swap(*$7);
        delete $7;
      }
      $$->selection.limit = $8;

      if ($5 != nullptr) {
        $$->selection.group_by.swap(*$5);
        delete $5;
      }
    }
    ;
calc_stmt:
    CALC expression_list
    {
      $$ = new ParsedSqlNode(SCF_CALC);
      $$->calc.expressions.swap(*$2);
      delete $2;
    }
    ;

expression_list:
    expression
    {
      $$ = new vector<unique_ptr<Expression>>;
      $$->emplace_back($1);
    }
    | expression COMMA expression_list
    {
      if ($3 != nullptr) {
        $$ = $3;
      } else {
        $$ = new vector<unique_ptr<Expression>>;
      }
      $$->emplace($$->begin(), $1);
    }
    ;
expression:
    expression '+' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::ADD, $1, $3, sql_string, &@$);
    }
    | expression '-' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::SUB, $1, $3, sql_string, &@$);
    }
    | expression '*' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::MUL, $1, $3, sql_string, &@$);
    }
    | expression '/' expression {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::DIV, $1, $3, sql_string, &@$);
    }
    | LBRACE expression RBRACE {
      $$ = $2;
      $$->set_name(token_name(sql_string, &@$));
    }
    | LBRACE select_stmt RBRACE {
      auto query = make_unique<SelectSqlNode>(std::move($2->selection));
      delete $2;
      $$ = new SubqueryExpr(SubqueryExpr::Mode::SCALAR, std::move(query));
      $$->set_name(token_name(sql_string, &@$));
    }
    | '-' expression %prec UMINUS {
      $$ = create_arithmetic_expression(ArithmeticExpr::Type::NEGATIVE, $2, nullptr, sql_string, &@$);
    }
    | '*' {
      $$ = new StarExpr();
    }
    | identifier DOT '*' {
      $$ = new StarExpr($1);
    }
    | value {
      $$ = new ValueExpr(*$1);
      $$->set_name(token_name(sql_string, &@$));
      delete $1;
    }
    | rel_attr {
      RelAttrSqlNode *node = $1;
      $$ = new UnboundFieldExpr(node->relation_name, node->attribute_name);
      $$->set_name(token_name(sql_string, &@$));
      delete $1;
    }
    | aggregate_expression {
      $$ = $1;
    }
    ;

aggregate_expression:
    identifier LBRACE expression RBRACE {
      $$ = create_aggregate_expression($1, $3, sql_string, &@$);
    }
    ;

rel_attr:
    identifier {
      $$ = new RelAttrSqlNode;
      $$->attribute_name = $1;
    }
    | identifier DOT identifier {
      $$ = new RelAttrSqlNode;
      $$->relation_name  = $1;
      $$->attribute_name = $3;
    }
    ;

projection_list:
    projection {
      $$ = new vector<unique_ptr<Expression>>;
      $$->emplace_back($1);
    }
    | projection_list COMMA projection {
      $$ = $1;
      $$->emplace_back($3);
    }
    ;
projection:
    expression { $$ = $1; }
    | expression AS identifier { $$ = $1; $$->set_alias($3); }
    | expression identifier { $$ = $1; $$->set_alias($2); }
    ;
relation_alias:
    %empty { $$ = nullptr; }
    | AS identifier { $$ = $2; }
    | identifier { $$ = $1; }
    ;
relation:
    identifier relation_alias {
      $$ = new RelationSqlNode;
      $$->name = $1;
      if ($2 != nullptr) {
        $$->alias = $2;
      }
    }
    ;
from_clause:
    %empty { $$ = nullptr; }
    | FROM rel_list { $$ = $2; }
    ;
rel_list:
    relation {
      $$ = new vector<RelationSqlNode>;
      $$->emplace_back(std::move(*$1));
      delete $1;
    }
    | rel_list COMMA relation {
      $$ = $1;
      $$->emplace_back(std::move(*$3));
      delete $3;
    }
    | rel_list INNER JOIN relation ON condition {
      $$ = $1;
      $4->join_condition.reset($6);
      $$->emplace_back(std::move(*$4));
      delete $4;
    }
    | rel_list JOIN relation ON condition {
      $$ = $1;
      $3->join_condition.reset($5);
      $$->emplace_back(std::move(*$3));
      delete $3;
    }
    ;

where:
    %empty { $$ = nullptr; }
    | WHERE condition { $$ = $2; }
    ;
condition:
    expression comp_op expression
    {
      $$ = new ComparisonExpr($2, unique_ptr<Expression>($1), unique_ptr<Expression>($3));
    }
    | identifier LBRACE rel_attr COMMA SSS RBRACE
    {
      if (strcasecmp($1, "semantic_match") != 0) {
        delete $3;
        yyerror(&@1, sql_string, sql_result, scanner, "Unknown two-argument predicate");
        YYERROR;
      }
      string rule($5 + 1, strlen($5) - 2);
      auto field = make_unique<UnboundFieldExpr>($3->relation_name, $3->attribute_name);
      delete $3;
      $$ = new SemanticMatchExpr(std::move(field), std::move(rule));
    }
    | condition AND condition
    {
      vector<unique_ptr<Expression>> children;
      children.emplace_back($1);
      children.emplace_back($3);
      $$ = new ConjunctionExpr(ConjunctionExpr::Type::AND, children);
    }
    | condition OR condition
    {
      vector<unique_ptr<Expression>> children;
      children.emplace_back($1);
      children.emplace_back($3);
      $$ = new ConjunctionExpr(ConjunctionExpr::Type::OR, children);
    }
    | LBRACE condition RBRACE { $$ = $2; }
    | expression IN LBRACE select_stmt RBRACE {
      auto query = make_unique<SelectSqlNode>(std::move($4->selection));
      delete $4;
      $$ = new SubqueryExpr(SubqueryExpr::Mode::IN, std::move(query), unique_ptr<Expression>($1));
    }
    | expression NOT IN LBRACE select_stmt RBRACE {
      auto query = make_unique<SelectSqlNode>(std::move($5->selection));
      delete $5;
      $$ = new SubqueryExpr(SubqueryExpr::Mode::NOT_IN, std::move(query), unique_ptr<Expression>($1));
    }
    | EXISTS LBRACE select_stmt RBRACE {
      auto query = make_unique<SelectSqlNode>(std::move($3->selection));
      delete $3;
      $$ = new SubqueryExpr(SubqueryExpr::Mode::EXISTS, std::move(query));
    }
    | NOT EXISTS LBRACE select_stmt RBRACE {
      auto query = make_unique<SelectSqlNode>(std::move($4->selection));
      delete $4;
      $$ = new SubqueryExpr(SubqueryExpr::Mode::NOT_EXISTS, std::move(query));
    }
    ;

comp_op:
      EQ { $$ = EQUAL_TO; }
    | LT { $$ = LESS_THAN; }
    | GT { $$ = GREAT_THAN; }
    | LE { $$ = LESS_EQUAL; }
    | GE { $$ = GREAT_EQUAL; }
    | NE { $$ = NOT_EQUAL; }
    | IS { $$ = IS_NULL; }
    | IS NOT { $$ = IS_NOT_NULL; }
    ;

// your code here
group_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | GROUP BY expression_list
    {
      // group by 的表达式范围与select查询值的表达式范围是不同的，比如group by不支持 *
      // 但是这里没有处理。
      $$ = $3;
    }
    ;
having:
    %empty { $$ = nullptr; }
    | HAVING condition { $$ = $2; }
    ;
order_by:
    %empty { $$ = nullptr; }
    | ORDER BY order_list { $$ = $3; }
    ;
order_list:
    expression order_direction {
      $$ = new vector<OrderBySqlNode>;
      $$->push_back({unique_ptr<Expression>($1), $2 != 0});
    }
    | order_list COMMA expression order_direction {
      $$ = $1;
      $$->push_back({unique_ptr<Expression>($3), $4 != 0});
    }
    ;
order_direction:
    %empty { $$ = true; }
    | ASC { $$ = true; }
    | DESC { $$ = false; }
    ;
limit:
    %empty { $$ = -1; }
    | LIMIT NUMBER { $$ = $2; }
    ;
load_data_stmt:
    LOAD DATA INFILE SSS INTO TABLE identifier fields_terminated_by enclosed_by
    {
      char *tmp_file_name = common::substr($4, 1, strlen($4) - 2);
      
      $$ = new ParsedSqlNode(SCF_LOAD_DATA);
      $$->load_data.relation_name = $7;
      $$->load_data.file_name = tmp_file_name;
      if ($8 != nullptr) {
        char *tmp = common::substr($8,1,strlen($8)-2);
        $$->load_data.terminated = $8;
        free(tmp);
      }
      if ($9 != nullptr) {
        char *tmp = common::substr($9,1,strlen($9)-2);
        $$->load_data.enclosed = $9;
        free(tmp);
      }
      free(tmp_file_name);
    }
    ;

fields_terminated_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | FIELDS TERMINATED BY SSS
    {
      $$ = $4;
    };

enclosed_by:
    /* empty */
    {
      $$ = nullptr;
    }
    | ENCLOSED BY SSS
    {
      $$ = $3;
    };

explain_stmt:
    EXPLAIN command_wrapper
    {
      $$ = new ParsedSqlNode(SCF_EXPLAIN);
      $$->explain.sql_node = unique_ptr<ParsedSqlNode>($2);
    }
    ;

set_variable_stmt:
    SET identifier EQ value
    {
      $$ = new ParsedSqlNode(SCF_SET_VARIABLE);
      $$->set_variable.name  = $2;
      $$->set_variable.value = *$4;
      delete $4;
    }
    ;

opt_semicolon: /*empty*/
    | SEMICOLON
    ;
%%
//_____________________________________________________________________
extern void scan_string(const char *str, yyscan_t scanner);

int sql_parse(const char *s, ParsedSqlResult *sql_result) {
  yyscan_t scanner;
  std::vector<char *> allocated_strings;
  yylex_init_extra(static_cast<void*>(&allocated_strings),&scanner);
  scan_string(s, scanner);
  int result = yyparse(s, sql_result, scanner);

  for (char *ptr : allocated_strings) {
    free(ptr);
  }
  allocated_strings.clear();

  yylex_destroy(scanner);
  return result;
}
