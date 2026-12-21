-- 07 AND 反写：文字顺序不是计划顺序
-- 比较等价写法，而不是把它误当成有无优化器的实验。
-- 已连接本分支 observer，且已选择含 studio_fulfillment_reviews 的数据库。
-- 新数据库可执行 setupSql；已有工作台教学表请跳过建表，不覆盖原数据。
-- 同一示例内全部语句须在同一连接执行；不同示例不依赖前例的会话设置。
-- 强制冷执行或刷新会提交评价并可能产生费用；输出 token 配额不是总 token 或费用上限。
-- 预期结果和适用条件详见教程网页。
-- 同一文件的语句请作为一个脚本运行，以保留会话设置和 SHOW SEMANTIC STATS 对应关系。

SET semantic_plan_order = 'auto';
SET semantic_batch_size = 0;
SET semantic_cache = 'off';
SET semantic_risk_weight = 1;
SET semantic_budget_tokens = 8192;
SET semantic_budget_rows = 16;
SET semantic_budget_calls = 16;
EXPLAIN SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE amount_cents > 50000
  AND SEMANTIC_MATCH(review_text, '客户明确抱怨送货晚于预期、等待过久或配送期间物流长期没有更新。排除仅提到包装破损、客服回复慢、到货及时或只担心会迟到的评价。')
ORDER BY order_id;
SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE amount_cents > 50000
  AND SEMANTIC_MATCH(review_text, '客户明确抱怨送货晚于预期、等待过久或配送期间物流长期没有更新。排除仅提到包装破损、客服回复慢、到货及时或只担心会迟到的评价。')
ORDER BY order_id;
SHOW SEMANTIC STATS;
EXPLAIN SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE SEMANTIC_MATCH(review_text, '客户明确抱怨送货晚于预期、等待过久或配送期间物流长期没有更新。排除仅提到包装破损、客服回复慢、到货及时或只担心会迟到的评价。')
  AND amount_cents > 50000
ORDER BY order_id;
SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE SEMANTIC_MATCH(review_text, '客户明确抱怨送货晚于预期、等待过久或配送期间物流长期没有更新。排除仅提到包装破损、客服回复慢、到货及时或只担心会迟到的评价。')
  AND amount_cents > 50000
ORDER BY order_id;
SHOW SEMANTIC STATS;
