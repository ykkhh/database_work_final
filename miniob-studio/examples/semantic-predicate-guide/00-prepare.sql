-- 在新建的空数据库中执行一次：建立 12 笔合成教学订单、金额索引与统计。
-- 不删除或覆盖已有表；若同名表已经存在，请切换到另一个空数据库。
-- 来自 shared/predicate-guide-data.json。不会调用模型。

CREATE TABLE studio_fulfillment_reviews (order_id CHAR(24), city CHAR(32), amount_cents INT, review_text CHAR(252), PRIMARY KEY (order_id));
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2401', '杭州', 128800, '说好周二到，周五才送来。蛋糕错过了家人的生日。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2402', '成都', 96800, '冷链单一直显示在分拨中心，整整三天没动静，催了两次。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2403', '上海', 73500, '晚上下单第二天就收到了，外盒却压坏了一个角。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2404', '杭州', 86500, '承诺当天送达，结果周末两顿饭都吃完了货才进门。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2405', '南京', 59800, '快递按时到了，问客服怎么保存等了很久才回复。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2406', '成都', 112000, '物流比预计早了半天，冰袋也还冻着。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2407', '杭州', 65900, '出库后没有更新，等到周四才收到，远超结账时的承诺。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2408', '上海', 48900, '活动结束两天才送到，下次不敢再买了。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2409', '南京', 50000, '包裹比约定晚到一天。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2410', '成都', 78900, '说好赶在晚餐前，等到第二天午饭才送来。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2411', '上海', 134600, '起初担心会迟到，还好赶上了聚餐，配送很准时。');
INSERT INTO studio_fulfillment_reviews VALUES ('FR-2412', '南京', 36800, '青菜很新鲜，份量也够。');
CREATE INDEX idx_studio_fulfillment_amount ON studio_fulfillment_reviews (amount_cents);
ANALYZE TABLE studio_fulfillment_reviews;
