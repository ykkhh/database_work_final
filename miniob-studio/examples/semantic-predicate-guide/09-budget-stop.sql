-- 09 预算拒绝：冷查询零输出额度
-- 验证实际 dispatch 不让估计绕过硬配额。
-- 已连接本分支 observer，且已选择含 studio_fulfillment_reviews 的数据库。
-- 新数据库可执行 setupSql；已有工作台教学表请跳过建表，不覆盖原数据。
-- 同一示例内全部语句须在同一连接执行；不同示例不依赖前例的会话设置。
-- 本机模型桥需可访问并能返回部署身份；本例不会请求供应商推理。
-- 不应发出供应商推理请求；某些运行前检查仍会访问本机桥的模型身份接口。
-- 本例预期拒绝：SEMANTIC_BUDGET_EXCEEDED。它用于演示边界。
-- 同一文件的语句请作为一个脚本运行，以保留会话设置和 SHOW SEMANTIC STATS 对应关系。

SET semantic_plan_order = 'sql_first';
SET semantic_batch_size = 1;
SET semantic_cache = 'off';
SET semantic_risk_weight = 1;
SET semantic_budget_tokens = 0;
SET semantic_budget_rows = 16;
SET semantic_budget_calls = 16;
SELECT order_id, city, amount_cents, review_text
FROM studio_fulfillment_reviews
WHERE amount_cents > 50000
  AND SEMANTIC_MATCH(review_text, '客户明确抱怨送货晚于预期、等待过久或配送期间物流长期没有更新。排除仅提到包装破损、客服回复慢、到货及时或只担心会迟到的评价。')
ORDER BY order_id;
