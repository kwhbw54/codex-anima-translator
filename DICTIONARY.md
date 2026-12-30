# SQLite用語辞書と翻訳品質評価

Batch 004では、日英韓のSQLite辞書を一度読み込み、ローカルOllamaへ送る合成チャットで一致した用語を補助情報に使う。評価セットは数量、役割、地名、固有名詞を扱う。[#10 SQLite用語辞書](https://github.com/kwhbw54/codex-anima-translator/issues/10) · [#9 ローカル受信翻訳](https://github.com/kwhbw54/codex-anima-translator/issues/9)

## v0.3.0の言語共通辞書・動的更新案

[仕様書](doc/spec-v0.3.0.md)の7・8節に、言語方向を指定する共通辞書、旧en/ko/ja SQLiteの読み取り互換、対象言語の訳語欠損・競合、スラングの方向別適用、使用中の外部JSON/SQLiteの再起動なし反映を記載する。元の図鑑と辞書は書き換えず、一致した用語だけを補助情報として使う。

正常更新は次の依頼から適用し、処理中の依頼には受付時の一貫した辞書を使う。不正な更新では最後の正常版を維持し、保存済み履歴を再送・置換しない。この節は次版の詳細案であり、以下の現行契約・再起動の手順がすでに変更されたとは扱わない。具体的な新しい物理スキーマは、旧形式互換とともに実装PRで提示する。

## 翻訳AIへの共通指示

[翻訳専用のAGENTS.md](data/translation/AGENTS.md)で、Codex Anima の MMORPG チャットを翻訳するよう指定する。受信時は[日本語訳の指示](data/translation/incoming.md)を加える。募集と参加希望の区別、難易度、周回数、人数、取引の単価やリアクションの解釈をモデルに任せる。これらのファイルはビルド時にアプリに組み込み、ChatGPT、OpenAI API、Gemini、Ollama、llama.cpp、Strata で共用する。送信用は共通指示とサービスごとの口調設定を使う。範囲選択による画面翻訳にはチャット用の指示を付けない。

リポジトリ直下の開発規約や、起動したフォルダー内の任意の Markdown ファイルはモデルに渡さない。

## 送信用翻訳

日本語の下書きから、選択した言語に対応する用語を探す。たとえば「今から猛毒に行く？」を英語に訳すときは「猛毒 → VG」を、韓国語に訳すときは図鑑にある対応名を優先してモデルに渡す。下書きはそのまま保持する。

図鑑に訳がない場合はダンジョンの設定、次に `chat-translation.json` の `terms` を使う。英語では `short_ja` に対応する `code` を使い、「湖庭園ハード」は「LG Hard」とする。同じ優先順位で訳が複数ある場合は候補を渡さない。受信用の定型文やスラングは逆引きしない。

## ファイル契約

用語ファイルはCACT向けに書き出した単体のSQLiteデータベースとする。`PRAGMA user_version` は `1`。テーブル `cact_terms` は `id INTEGER PRIMARY KEY` と、`en`、`ko`、`ja` の `TEXT` 列を持つ。元データベースとは別ファイルにし、書き出しを終えて接続を閉じてから指定する。作成例に含む固有名詞と会話は合成データ。[合成辞書のSQL](fixtures/term_dictionary.sql)

- 接続は読み取り専用かつ `immutable` とし、読み込み後に閉じる。WALまたはロールバックジャーナルが残るファイルは受け付けない。ファイルは16 MiB・8,192行まで。用語ごとに1行の文字列で96 UTF-16単位まで受け付ける。[QtのSQLite接続オプション](https://doc.qt.io/qt-6/sql-driver.html#qsqlite-for-sqlite-version-3-and-above) · [SQLiteのURIパラメーター](https://www.sqlite.org/uri.html#coreqp)
- `NULL`、空欄、不正な用語はその方向の候補から除く。検索ではUnicode NFKCと大小文字の折り畳みを適用する。同じ正規化済み表記に複数の訳語が対応する場合は、その翻訳方向の結果を空にする。
- `TermDictionary::lookup` は完全一致の名称検索。メール添付で使う際は、空の結果を元の名称に戻し、数量と金額はそのまま利用できる。メール画面と受信処理の統合は後続工程。[#24 メール翻訳ビューアー](https://github.com/kwhbw54/codex-anima-translator/issues/24)
- 合成チャットでは英文の単語境界と、韓国語の代表的な後置助詞を扱う。重なる候補は長い語を優先し、1メッセージの補助情報は重複を除いて8件まで。原文を保持し、一致した用語だけを同じ翻訳リクエストに加える。辞書の指定がない場合や読み込めない場合も翻訳を続ける。

## 英語のチャットスラング

Windows・Linux 共通の[標準スラング辞書](data/chat-slang.json)はアプリに組み込まれている。試合後のあいさつ、感謝や謝罪、離席、PT募集、戦闘、取引、ネット略語を収録。受信した短文が一致すると、翻訳サービスを呼ばずに原文と短い訳をまとめて表示する。発信用の文章には付けない。

| 直前の発言 | 今回の表示 |
| --- | --- |
| なし | `gg（おつ！）` |
| なし | `GG :)（楽しかった！）` |
| なし | `GG EZ（楽勝ｗ ※煽り）` |
| gl | `You too（そっちもがんば！）` |
| gn | `You too（そっちもおやすみ！）` |
| ty | `np（どういたしまして！）` |
| sry | `np（気にすんな！）` |

`chat-translation.json` の `phrases`、利用者が追加・変更した `rules`、スラング辞書に発言全体が一致するときは、登録された訳をローカルで表示する。旧版の設定に残る[標準の文パターン](data/legacy-chat-patterns.json)は、設定ファイルを変更せず読み飛ばす。それ以外の翻訳対象は、送信が許可されたモデルに本文と一致する用語を渡す。

スラングは先頭の `/all` を除いた発言全体で照合する。全角と半角、大小文字、連続する空白を揃え、末尾の感嘆符や一部の顔文字も認識する。原文の表記はそのまま残す。長文に含まれる文字列は切り出さない。

一般・叫ぶ・全体・PT・ギルドで翻訳対象の発言を受けたときは、同じチャンネル・同じ取得元で20秒以内に別の発言者が話した直前の1件だけを返事の手掛かりにする。名前が不明なときや、ささやき、フレンドの小窓、手動の範囲翻訳では単独の意味を使う。チャンネルごとの手掛かりは辞書の見出しと画面上の行への参照で管理する。話者の意図や皮肉の判定は行わない。

ゲームのダンジョン略称・英語名・英語の別名は標準スラングから除外する。例えば `IC` は「背徳」として用語表に渡す。`I see` は「なるほど」の短縮表示になる。モデルが訳文に残した略称は表示時に置き換えない。

### 自分用の訳を設定する

設定フォルダーの `chat-translation.json` を開き、ほかの項目を残したまま `slang` を次の例のように変更して再起動する。古い設定にこの項目がなければトップレベルに追加できる。

```json
"slang": {
  "gg": "いい勝負！",
  "tysm": "めっちゃ感謝！",
  "gg ez": false
}
```

文字列で短い訳を追加・変更し、`false` でその表記の短縮表示を止める。たとえば `gg ez` を止めても `ggez` は残る。無効にした表記は通常の翻訳処理に進む。大文字・小文字だけが違う重複は登録できない。以前の設定ファイルは書き換えず、`slang` のない旧設定で標準訳のままの `ty`、`thx`、`np`、`brb`、`omw` は新しい表示に切り替える。`phrases` で個別に設定した訳があればそちらを優先する。

### 参考にした用例

英語の意味と使いどころを次の資料で確認し、ゲーム中に短く読める日本語を CACT 向けに作成した。

- [British Council のゲーム英語](https://englishonline.britishcouncil.org/blog/articles/25-english-gaming-phrases-and-what-they-mean/) と [AFRAS の gg 関連表現](https://afras.jp/column/3336/)
- [Warcraft Wiki の MMO 略語集](https://warcraft.wiki.gg/wiki/Acronym_Guide) と [World of Warcraft のマニュアル](https://bnetcmsus-a.akamaihd.net/cms/template_resource/263A8NGR8HLZ1556919642368.pdf#page=177)
- Slang.net の[ゲーム用語](https://slang.net/terms/online_gaming)・[チャット用語](https://slang.net/terms/online_chat)、[BBC Learning English の You too の用例](https://downloads.bbc.co.uk/learningenglish/features/qanda/bbc_qanda_using_me_too_and_you_too.pdf)

## 韓国語のフィールド募集

Linux・Windowsともに、設定フォルダーの `chat-translation.json` にある `ko_field_areas` で韓国語の地名と略称を管理する。地名を追加するときは、[標準設定](data/chat-translation.json)の同じ項目に倣い、韓国語の表記をキー、日本語の地名を値として追加してCACTを再起動する。再ビルドは不要。地名はハングルと空白で32文字まで、一覧は64件まで。

登録した地名はモデルに渡す用語表で使う。例えば `해오름` は「日の出の山」、`해오름 마을` は「日昇りの町」、`해오름 요새` は「日の出の山の砦」と区別する。

旧設定に `ko_field_areas` がなければ、ファイルを書き換えずに同梱の地名一覧を使う。旧設定を拡張する場合は標準設定からこの項目全体をコピーする。`terms.ko` にも同じ表記があればそちらの訳が優先される。保存した訳文は履歴でもそのまま表示する。解説文の混入を検出した行と空欄だけが辞書での補完対象になる。

## 図鑑CSVからの書き出し

`tools/export_dictionary.py` はローカル図鑑の書き出し済みCSVを読み、CACT用SQLiteを別ファイルに作成する。Python 3.8以上と標準ライブラリの `sqlite3` を使う。入力はUTF-8（BOM可）の `Name_en`、`Name_ko`、`Name_ja` 列。2言語以上に有効な名称がある行を取り込み、同じ名称の組はまとめる。訳語が競合する行は残し、方向ごとの判定はCACTが行う。

図鑑1.0.62の `items.csv` は単体で辞書の行数上限を超える。以下の例では `ItemClass` 列があるCSVから `USEUP`（消耗品）と `MISC`（雑貨）を選び、スキルと地図の名称を加える。出力先にはCACTのチェックアウト外に作ったディレクトリを指定する。

~~~sh
cact_definitions=/path/to/game-definitions
cact_maps=/path/to/world-minimap-images
cact_dictionary=/path/to/local-dictionaries/terms-v1.sqlite

python3 tools/export_dictionary.py --output "$cact_dictionary" \
  --item-class USEUP --item-class MISC \
  "$cact_definitions/items.csv" "$cact_definitions/skills.csv" "$cact_maps/mapping.csv"

./build/cact-overlay --ollama-model qwen2.5:1.5b --dictionary "$cact_dictionary"
~~~

入力CSVは合計64 MiBまで。型や件数は既存のファイル契約に従う。既存の出力先や上限超過はエラーになる。書き出しを完了したSQLiteだけを読み取り専用の新規ファイルとして配置するので、更新時は新しいファイル名を指定する。図鑑CSVと生成した実用語辞書はローカルに置く。

### Batch 006の確認

図鑑1.0.62の上記の選択で日英韓6,395行を出力した。元CSV3件のSHA-256は前後で一致し、SQLiteの `quick_check` は成功した。非特権のCACTで実際の辞書を `--dictionary` から読み込み、ループバックの合成応答で2件の翻訳要求を処理した。辞書の内容は終了後も一致した。

自動テストは合成CSVで、列順とBOM、欠損と競合、選んだアイテム分類、既存ファイルと元CSVの保護、行数上限、CACTからの読み込みを確認する。Pythonが利用可能な場合は `cact-dictionary` に含まれる。Debug・Release・ASan/UBSanのCTestは各8/8合格。実用語辞書を使った実モデルの翻訳品質と、装備・クエストまで範囲を広げた場合の評価は今後の検証対象。

## 起動と評価

UbuntuのSQLiteドライバーは `libqt6sql6-sqlite`。Ollamaはローカル専用モードで起動する。[Ollamaの準備とビルド手順](TRANSLATION.md#起動)

~~~sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure

cact_fixture_dir=$(mktemp -d)
python3 - "$cact_fixture_dir/terms.sqlite" <<'PY'
from pathlib import Path
import sqlite3
import sys

with sqlite3.connect(sys.argv[1]) as database:
    database.executescript(Path('fixtures/term_dictionary.sql').read_text(encoding='utf-8'))
PY

./build/cact-overlay --ollama-model qwen2.5:1.5b --dictionary "$cact_fixture_dir/terms.sqlite"

# 用語辞書なし・ありの順で評価する
./build/cact-translation-quality --ollama-model qwen2.5:1.5b
./build/cact-translation-quality --ollama-model qwen2.5:1.5b --dictionary "$cact_fixture_dir/terms.sqlite"
~~~

評価器は組み込みの合成8ケースを使い、訳文と未達項目を出力する。必須語や個数表現を確認し、参照訳が条件を満たすことと、既知の誤訳が検出されることは、モデルなしでCTestに含める。実モデル評価は、完了した翻訳が条件を満たさない場合は終了コード `1`、翻訳要求や設定の失敗は `2`。文全体の意味、否定、自然さは目視評価の対象。[合成評価ケース](fixtures/translation_quality.json)

## 確認結果

Ubuntu 26.04.1、Qt 6.10.2でDebug・Release・ASan/UBSanのCTestが各7/7合格。完全一致、欠損・競合、ファイルが存在しない場合、辞書の上限、韓国語の助詞、ローカル翻訳リクエストの原文と補助情報を検証した。Wayland・XWaylandのQtテストは各13件合格。実Ollamaを使ったオーバーレイ起動では、有効な辞書と存在しない辞書の両方で合成2件が翻訳された。読み取り専用ファイルの比較と実Ollama評価のSHA-256照合で、辞書ファイルの内容が一致することを確認した。

前バッチと同じOllama 0.40.15を使い、Ryzen AI Max+ 395のCPUのみ、コンテナ6 CPU・8 GiB、クラウド機能無効の状態で測定した。各条件で `qwen2.5:1.5b` をロードしてから同じ8件を翻訳した。

| 条件 | EN→JA | KO→JA | 全必須項目を満たしたケース |
| --- | ---: | ---: | ---: |
| 辞書なし | 0/4 | 0/4 | 0/8 |
| 辞書あり | 4/4 | 2/4 | 6/8 |

辞書ありでは回復薬、ヒーラー、合成固有名詞が改善した。韓国語の残り2件では、個数の韓国語表記が残る場合と、3個を3種に置き換える誤訳があった。Batch 004では実ゲーム通信、図鑑からの実データ書き出し、長文、多数モデルの品質は未検証だった。正式採用モデルは保留。
