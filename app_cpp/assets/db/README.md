# assets/db — 卡牌数据库

| 文件 | 内容 |
| --- | --- |
| `cards.db` | SQLite 卡牌库，表 `cards`（1646 张现行卡）：`card_id`（网站 id）、`nation`、`set_name`、`card_type`、`rarity`、`reserved`、`name_zh`、`description`（英文）、`description_zh` |

## 用途

只供 `tools/extract_card_details.py` 离线提取数据，记牌器运行时不读这里（数据已编进 `card_details.inc`）。
提取时用它补全卡牌描述、纠正错误卡名、收录本地卡名表里没有的新卡，并生成拼写容错索引。

## 注意

- `card_id` 是网站 id，与游戏内部名（`card_<类型>_<stem>`）不是同一套命名：同 stem 不一定是同一张牌
  （网站 `retribution` 是“惩戒”，游戏 `card_event_retribution` 是开发惩戒的“激怒”），网站 id 还会丢掉带重音的字母
  （`152e_rgiment`）。对应规则见 `extract_card_details.py` 的 `merge_project_db`。
- 数据库为 WAL 模式，读取时请用只读方式打开（`file:cards.db?mode=ro`），避免生成 `-wal` / `-shm` 附属文件。
- 更新本库后重新运行：
  ```
  python tools/extract_card_details.py
  python gen_data_inc.py
  build.cmd
  ```
