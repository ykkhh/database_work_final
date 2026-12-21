-- 15 反例：草稿不可用于查询
-- 发布状态在内核生效，不只靠页面禁用按钮。
-- 已连接本分支 observer，且已选择含 studio_fulfillment_reviews 的数据库。
-- 新数据库可执行 setupSql；已有工作台教学表请跳过建表，不覆盖原数据。
-- 同一示例内全部语句须在同一连接执行；不同示例不依赖前例的会话设置。
-- guide_delivery_draft_probe:1尚不存在；重复演示请用新版本/新测试库。
-- 不应发出供应商推理请求；某些运行前检查仍会访问本机桥的模型身份接口。
-- 本例预期拒绝：SEMANTIC_DEFINITION_UNPUBLISHED。它用于演示边界。
-- 同一文件的语句请作为一个脚本运行，以保留会话设置和 SHOW SEMANTIC STATS 对应关系。

CREATE SEMANTIC guide_delivery_draft_probe VERSION 1
AS '客户明确抱怨送货晚于预期、等待过久或配送期间物流长期没有更新。排除仅提到包装破损、客服回复慢、到货及时或只担心会迟到的评价。'
POSITIVE '说好周二到，周五才送来。蛋糕错过了家人的生日。'
NEGATIVE '晚上下单第二天就收到了，外盒却压坏了一个角。'
DRAFT;
SET semantic_plan_order = 'auto';
SET semantic_batch_size = 0;
SET semantic_cache = 'on';
SET semantic_risk_weight = 1;
SET semantic_budget_tokens = 8192;
SET semantic_budget_rows = 16;
SET semantic_budget_calls = 16;
SELECT order_id FROM studio_fulfillment_reviews
WHERE SEMANTIC_MATCH(review_text, '@guide_delivery_draft_probe:1');
