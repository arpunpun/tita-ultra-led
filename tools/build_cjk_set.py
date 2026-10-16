#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/build_cjk_set.py — 產出 `tools/cjk_chars.txt`（LVGL CJK 字庫嘅**唯一輸入**）。

點解要獨立一支腳本：字集係「燒幾多 KB 落 flash」同「實際覆蓋幾多字」之間嘅取捨，
  呢個決定必須可重跑、可對帳，唔准靠邊寫邊諗估一串字（估嘅字集冇判詞，改日唔知點解
  有邊個字係空心方框）。本腳本把兩個來源量化：
  · **領域詞**（`--domain-file`，默認內嵌）＝HUD 真正要顯示嘅內容：天氣／行程／導航／
    充電／媒體用語。呢啲字出現頻率唔高但**缺一個就係畫面上一個空心方**，所以一律強制入選。
  · **本倉語料高頻字**（README＋docs＋src 註解，全部繁體）＝用家自己嘅書寫詞彙，按頻次排序
    補到上限。 Coverage 曲線會印出（top-N 佔全語料百分比），字集大小係量出嚟嘅唔係猜出嚟。

口徑：
  · 只收 CJK（U+3400–U+4DBF／U+4E00–U+9FFF）；ASCII／°・ 等由 `--extra` 逐字補（字體本身有）。
  · **唔收簡體異體**：Noto Sans TC 有簡體碼位，但用家輸入以繁體為主，兩套都收＝字庫翻倍。
    呢條規矩靠**人**守：`simplified_candidates()` 用 opencc 逐字 s2t 列出疑似簡體／異體，
    只印報表、唔自動剔（char 級 s2t 會連 峰/群/游/里/台 一齊誤殺 ⇒ 誤殺嘅後果由「浪費
    flash」升級做「畫面食空心方框」）。睇到 `??` 行要逐字覆核，確認係漏字就改 `DOMAIN_WORDS`
    源頭，唔准喺腳本入面做第二次猜測。
    缺字時嘅行為同判詞見 README 嘅 CJK 節（枱架側先報缺字，唔使上板先知道）。
  · 輸出排序＋去重 ⇒ 同 `gen_font_universal.py` 嘅 SPARSE_TINY 前提一致（unicode offset 升序
    ＝ glyph id 連續）。
用法：
    py -3 tools/build_cjk_set.py --max 1200            # 覆寫 tools/cjk_chars.txt
    py -3 tools/build_cjk_set.py --max 1200 --dry-run  # 只印報表，唔寫檔
"""
import argparse
import collections
import pathlib
import sys

# 領域詞：HUD 會畫嘅中文。逐類寫明邊個功能用，唔准当「常用字」任意增刪。
# ⚠ 呢度每一個字都會變做 flash 入面嘅 glyph ⇒ 錯字（簡體字形／別字）唔係美觀問題，
#   係「燒咗一個永遠用唔著嘅字形」。改之前先 `py -3 tools/build_cjk_set.py --dry-run`
#   睇覆蓋報表，再用繁簡對照工具核字（本倉口徑：逐字 diff，唔准靠目測）。
DOMAIN_WORDS = """
多雲陰晴雷陣雨毛毛雨大雨細雨豪雨暴雨冰雹雪霜霧霾颱風強風陣風微風乾燥潮濕涼爽寒冷溫熱氣度高低
現在今日今晨明晚今晚夜上午下午中午傍晚凌晨週星期幾點分鐘秒小時號月年節日期提醒行事曆
會議開會討論拜訪客戶簡報專案進度交期審查電話郵件訊息通知留言約會聚餐午餐晚餐下午茶生日結婚
紀念接送小朋友學校放學家教才藝補習班睇醫生門診體檢牙醫藥房取藥復健健身游泳瑜伽差旅機票高鐵
火車巴士的士停車場服務區收費站交流道隧道橋樑路段工地壅塞順路附近鄰里路街巷道弄樓層電梯門牌
地址回家公司工廠倉庫機場飯店民宿公園山海岸湖港口碼頭夜市商圈超市便利店雜貨舖新聞
氣溫攝氏華氏度體感紫外線指數空氣品質細懸浮微粒能見度日落日出月出潮汐雨量風向
車速檔位停車倒車前行方向盤煞車油門電池電量續航里程公里平均消耗功率動能回收電壓電流
導航左轉右轉前方距離到達出發目的地途經點車道限速號誌紅綠黃燈暫停讓車行人自行車實測軌跡
音樂歌曲專輯藝人播放暫停停止下一首上一首循環隨機歌單電台播客音訊媒體點播收藏列表
車主簡報歡迎回車今日路況請注意保持距離安全接管系統偵測異常無法連線網路斷線重新搜索
零一二三四五六七八九十百千萬兩半第週末昨斑馬禮讓東西南北
"""

# 只靠 codepoint 區間判「CJK 字」，唔准喺源碼寫字面範圍（字形近似＋簡繁共享字會睇錯，
#   本倉 §143 毛筆 sweep 就係靠逐字對帳先捉到漏）。
CJK_RANGES = ((0x3400, 0x4DBF), (0x4E00, 0x9FFF))


def is_cjk(ch: str) -> bool:
    o = ord(ch)
    return any(lo <= o <= hi for lo, hi in CJK_RANGES)


def simplified_candidates(chars):
    """用 opencc 逐字 s2t 標出「疑似簡體／異體」碼位，**只出報告、唔自動剔**。

    點解唔自動剔（呢度係本次取捨，下次唔准再把佢當過濾器接落去）：char 級 s2t 分唔出
    「簡體」同「正規繁體異體」——`峰`(vs 峯)、`群`(vs 羣)、`恒`(vs 恆)、`游`(游泳)、
    `里`(鄰里)、`台`(電台) 全部俾佢報「要轉」；自動剔即係親手把呢啲常用繁體字從字庫
    刪除，症狀由「多燒一粒用唔著嘅 glyph」升級做「畫面食空心方框」，方向錯咗。
    真正唔該改嘅漏（§S7 曾把 `车主` 寫落 DOMAIN_WORDS）由下面嘅 DOMAIN 段報表指出，
    然後**改源頭字串**，唔准喺度做二次猜測。opencc 唔在 ⇒ 明文警告，唔准靜默當檢查過。
    """
    try:
        import opencc
    except ImportError:
        return None
    conv = opencc.OpenCC("s2t")
    return [ch for ch in chars if conv.convert(ch) != ch]


def corpus_counter(root: pathlib.Path):
    cnt = collections.Counter()
    files = [p for p in root.rglob("*.md")
             if ".pio" not in p.parts and "node_modules" not in p.parts]
    for sub in ("src", "tools"):
        d = root / sub
        if d.is_dir():
            files += [p for p in d.rglob("*") if p.is_file()
                      and p.suffix in (".cpp", ".c", ".h", ".py", ".ts")]
    for p in files:
        try:
            text = p.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for ch in text:
            if is_cjk(ch):
                cnt[ch] += 1
    return cnt, len(files)


# 預設「非 CJK 額外字形」：ASCII 可印字元＋HUD 會用到嘅符號／繁體標點。
#   為咗「同一行混中英文」（`26°C 多雲`）用**一粒字體**就食晒，唔靠 LVGL fallback
#   （montserrat_16 係 vendored `const lv_font_t`，本倉唔准改佢去接 fallback 鏈）。
EXTRA_GLYPHS = ("".join(chr(c) for c in range(0x20, 0x7F)) +
                "°·±×→←↑↓、。：；？！（）「」『』，～")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max", type=int, default=1200,
                    help="CJK 上限（含領域詞）；超過即截斷低頻字。EXTRA_GLYPHS 另計")
    ap.add_argument("--out", default="tools/cjk_chars.txt")
    ap.add_argument("--extra", default=EXTRA_GLYPHS,
                    help="非 CJK 額外字形（逐字），唔食 --max 預算")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    root = pathlib.Path(__file__).resolve().parents[1]
    cnt, nfiles = corpus_counter(root)
    total = sum(cnt.values())

    domain = []
    seen = set()
    for ch in DOMAIN_WORDS:
        if is_cjk(ch) and ch not in seen:
            seen.add(ch)
            domain.append(ch)

    # 領域詞都係手寫 ⇒ 疑似簡體一律攤出嚟逐字覆核（唔准靜默收，亦唔准自動剔：
    #   見 `simplified_candidates` 嘅取捨說明，游/里/台 呢類正體係會俾 s2t 誤殺嘅）
    domain_simp = simplified_candidates(domain)
    if domain_simp is None:
        print("!! opencc 唔在 ⇒ 本次冇做簡體覆核，「唔收簡體異體」口徑未驗證")
        domain_simp = []
    elif domain_simp:
        print("?? DOMAIN_WORDS 疑似簡體／異體（人手逐字覆核，本腳本唔自動剔）: "
              + " ".join("%s(U+%04X)" % (c, ord(c)) for c in domain_simp))

    ranked_pool = [c for c, _ in cnt.most_common() if c not in seen]
    pool_simp = simplified_candidates(ranked_pool) or []
    if pool_simp:
        print(f"?? 高頻榜有 {len(pool_simp)} 粒被 s2t 標做疑似簡體（語料噪音，照收不動，"
              f"要剔請逐字落 DOMAIN 之外手改）: {''.join(pool_simp[:60])}"
              f"{'…' if len(pool_simp) > 60 else ''}")
    room = max(0, args.max - len(domain))
    ranked = ranked_pool[:room]
    cjk_set = set(domain) | set(ranked)
    extras = {ch for ch in args.extra if not is_cjk(ch)}
    charset = sorted(cjk_set | extras)

    # 覆蓋率：以本倉語料做基準（領域詞可能唔喺語料入面，照計 frequencies=0 ⇒ 只增唔減）
    cov = sum(cnt[c] for c in charset)
    print(f"corpus files={nfiles} unique={len(cnt)} tokens={total}")
    print(f"domain cjk={len(domain)} ranked taken={len(ranked)} extras={len(extras)} "
          f"charset={len(charset)} corpus coverage={100.0*cov/max(1,total):.2f}%")
    budget_px16 = len(charset) * 100 / 1024
    print(f"approx bitmap@16px ~{budget_px16:.0f} KiB (+ glyph_dsc "
          f"{len(charset)*12/1024:.0f} KiB)")
    if args.dry_run:
        return
    out = root / args.out
    # 一行一字易 diff，但檔會好長；改做 80 字/行連續塊（同字庫本身係「一串字」嘅讀法一致）
    text = "".join(charset)
    lines = [text[i:i + 80] for i in range(0, len(text), 80)]
    out.write_text("# tools/build_cjk_set.py --max %d 產出（一行 80 字，內容即字集，"
                   "# 開頭 # 行係註解，gen 腳本會剝走）\n%s\n" %
                   (args.max, "\n".join(lines)), encoding="utf-8")
    print(f"wrote {args.out}: {len(charset)} chars")


if __name__ == "__main__":
    sys.exit(main())
