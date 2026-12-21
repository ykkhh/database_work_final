#pragma once

#include "sql/operator/physical_operator.h"

class ViewPhysicalOperator : public PhysicalOperator
{
public:
  ViewPhysicalOperator(Table *view, string alias) : tuple_(view, std::move(alias)) {}
  PhysicalOperatorType type() const override { return PhysicalOperatorType::VIEW; }
  RC open(Trx *trx) override { return children_.front()->open(trx); }
  RC next() override { return children_.front()->next(); }
  RC close() override { return children_.front()->close(); }
  Tuple *current_tuple() override
  {
    tuple_.set_source(children_.front()->current_tuple());
    return &tuple_;
  }

private:
  class ViewTuple : public Tuple
  {
  public:
    ViewTuple(const Table *view, string alias)
        : view_(view), alias_(alias.empty() ? view->name() : std::move(alias))
    {}
    void set_source(const Tuple *source) { source_ = source; }
    int cell_num() const override { return view_->table_meta().field_num(); }
    RC cell_at(int index, Value &value) const override { return source_->cell_at(index, value); }
    RC spec_at(int index, TupleCellSpec &spec) const override
    {
      if (index < 0 || index >= cell_num()) {
        return RC::NOTFOUND;
      }
      spec = TupleCellSpec(alias_.c_str(), view_->table_meta().field(index)->name());
      return RC::SUCCESS;
    }
    RC find_cell(const TupleCellSpec &spec, Value &value) const override
    {
      if (alias_ != spec.table_name()) {
        return RC::NOTFOUND;
      }
      for (int i = 0; i < cell_num(); ++i) {
        if (strcmp(view_->table_meta().field(i)->name(), spec.field_name()) == 0) {
          return cell_at(i, value);
        }
      }
      return RC::NOTFOUND;
    }

  private:
    const Table *view_;
    string alias_;
    const Tuple *source_ = nullptr;
  };

  ViewTuple tuple_;
};
