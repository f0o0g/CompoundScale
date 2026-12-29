#pragma once
#include "market.hpp"

namespace cs {

/// 按业务标识索引原批次中的记录。指针只在源 JSON 未被修改且仍然存活时有效。
using RecordIndex = std::map<std::string, const json*>;

/// 修订次数包括撤销版本，active 只保留收盘时仍生效的记录。
struct DatedRecords {
    RecordIndex active;
    std::size_t revisions = 0;
};

/// 财报按报告期、股本按生效日归并，同一日期只采用收盘时可见的最新版本。
DatedRecords dated_records(const json& rows, const char* date_field, const std::string& day);

/// 按事件编号选择分红版本并排除撤销。除息日可以被更正，调用方须在选版后再限定区间。
RecordIndex dividend_versions(const json& rows, const std::string& day);

/// 使用同一公司、同一截止日已选出的事件，避免为每个分红区间重新选版。
const json* dividend_review(const json& company, const std::string& day, const std::string& start,
                            const RecordIndex& events);

/// 上年同日，闰年 2 月 29 日对应上年的 2 月 28 日。
std::string previous_year(const std::string& day);

}
