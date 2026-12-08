PRAGMA user_version = 1;

CREATE TABLE cact_terms (
    id INTEGER PRIMARY KEY,
    en TEXT,
    ko TEXT,
    ja TEXT
);

INSERT INTO cact_terms(en, ko, ja) VALUES
    ('healing potion', '회복약', '回復薬'),
    ('healing potions', NULL, '回復薬'),
    ('healer', '치유사', 'ヒーラー'),
    ('north gate', '북문', '北門'),
    ('square', '광장', '広場'),
    ('Silverbell Square', '은방울 광장', '銀鈴広場'),
    ('Moonleaf Core', '달잎 핵', '月葉の核'),
    ('Windmark Camp', '바람표식 야영지', '風標の野営地');
