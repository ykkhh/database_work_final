-- 11 语义筛选之后由SQL聚合
-- 先决定哪些订单符合口径，再按城市 COUNT/SUM。
-- 已连接本分支 observer，且已选择含 studio_fulfillment_reviews 的数据库。
-- 新数据库可执行 setupSql；已有工作台教学表请跳过建表，不覆盖原数据。
-- 同一示例内全部语句须在同一连接执行；不同示例不依赖前例的会话设置。
-- 缓存未命中的评价会提交给配置的模型服务，可能产生费用。输出额度不含输入 token。
-- 预期结果和适用条件详见教程网页。
-- 同一文件的语句请作为一个脚本运行，以保留会话设置和 SHOW SEMANTIC STATS 对应关系。

SET semantic_plan_order = 'sql_first';
SET semantic_batch_size = 0;
SET semantic_cache = 'on';
SET semantic_risk_weight = 1;
SET semantic_budget_tokens = 8192;
SET semantic_budget_rows = 16;
SET semantic_budget_calls = 16;
SELECT city, COUNT(*) AS complaint_orders, SUM(amount_cents) AS complaint_cents
FROM studio_fulfillment_reviews
WHERE amount_cents > 50000
  AND SEMANTIC_MATCH(review_text, '客户明确抱怨送货晚于预期、等待过久或配送期间物流长期没有更新。排除仅提到包装破损、客服回复慢、到货及时或只担心会迟到的评价。')
GROUP BY city
ORDER BY city;
SHOW SEMANTIC STATS;
