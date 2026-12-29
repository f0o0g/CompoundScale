#pragma once
#include "platform.hpp"
#include <nlohmann/json.hpp>
#include <map>
#include <string>
#include <vector>

namespace cs {
using json = nlohmann::json;

/// 一个已校验的行情发布版本。筛选、历史回放和证据查询都使用同一批次和交易日历。
struct Market {
    json data;
    std::vector<std::string> dates;  // 升序、去重，包含有名录或日历但缺报价的日期。
    std::string version, updated, mode;

    /// 校验证券身份、行情和披露，按交易日整理报价后生成可重放的版本号。
    explicit Market(json batch, std::string updated_at, std::string kind);

    /// 按代码查找本批次中的证券，含历史退市股。未收录时返回空指针，在市资格由 member 判断。
    const json* find_security(const std::string& code) const;
    /// 判断当日在市资格。已知名录还需匹配上市日期，停牌不影响在市资格。
    bool member(const json& company, const std::string& day) const;
    /// 历史筛选另要求当时已有覆盖依据，避免把最新名单回填到过去。
    bool in_screen(const json& company, const std::string& day) const;
    json member_dates(const std::string& code) const;

    /// 核对区间行情缺口、在市名单和截止日可见的披露。
    json coverage(std::string start, std::string end) const;
    /// 按指定估值口径筛选，index 为真时仅保留当日已确认的指数成分。
    json screens(const std::string& date, bool annual, bool whole, bool index) const;
    /// 返回截至所选交易日的个股行情、分位和两种口径的估值依据。
    json history(const std::string& code, const std::string& date, bool whole) const;
    /// 从指标编号还原证券、日期和估值口径，复算指标及其证据。
    json evidence(const std::string& id) const;

private:
    // 批次中的代码和证券顺序在构造时确定。保存下标，拷贝快照时不会指向旧批次。
    std::map<std::string, std::size_t> security_positions;
};

/// 读取批次并核验清单、文件摘要和人工核验记录的来源。
json import_batch(const fs::path& dir);

/// annual 选择年报或滚动口径，whole 选择公司整体或 A 股视角。缺失指标附原因。
json valuation(const json& company, const std::string& date, bool annual, bool whole);

/// 同一收盘时点的两种口径，共用行情、股本和披露版本。
struct ValuationPair {
    json rolling, annual;
};
ValuationPair valuations_on(const json& company, const std::string& day, bool whole);

json percentiles(const json& history, const std::string& day);
json financial_history(const json& company, const std::string& day);
json financial_summary(const json& company, const std::string& day);

/// 以沪市 15 点收盘为界，仅有日期的公告从下一交易日起可见。
bool visible(const std::string& pub, const std::string& date);
/// 返回当日有效的最近一条股本记录。以下查询返回的指针均借用原批次数据。
const json* effective_shares(const json& company, const std::string& day);
/// 合并可见的累计利润表和财报，同一时点人工核验或撤销记录优先。
std::map<std::string, const json*> income_versions(const json& company, const std::string& day, bool include_filings);
/// 分红核验须覆盖所选区间，并且仍与最新可见事件一致，否则返回空指针。
const json* dividend_review(const json& company, const std::string& day, const std::string& start);
std::string publication_key(std::string pub);
bool priced_quote(const json& quote);
bool valid_date(const std::string& date);
bool published(const std::string& timestamp);
}
