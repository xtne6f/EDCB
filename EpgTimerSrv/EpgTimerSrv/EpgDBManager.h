#pragma once

//正規表現エンジンを常にstd::wregexにする場合はこのマクロを定義する
//#define EPGDB_STD_WREGEX

//std::wregexをSRELLのwregexで置き換える場合はこのマクロを定義する
//#define EPGDB_REPLACE_WREGEX_WITH_SRELL

//正規表現エンジンを常にCOMのRegExpオブジェクトにする場合はこのマクロを定義する
//#define EPGDB_VBSCRIPT_REGEXP

#if defined(EPGDB_STD_WREGEX) && defined(EPGDB_VBSCRIPT_REGEXP)
#error "Both EPGDB_STD_WREGEX and EPGDB_VBSCRIPT_REGEXP are defined."
#endif
#if defined(EPGDB_VBSCRIPT_REGEXP) && !defined(_WIN32)
#error "EPGDB_VBSCRIPT_REGEXP is only for _WIN32 environment."
#endif

#include "../../Common/StructDef.h"
#include "../../Common/EpgDataCap3Def.h"
#include "../../Common/ThreadUtil.h"
#include <functional>
#ifndef EPGDB_VBSCRIPT_REGEXP
#ifdef EPGDB_REPLACE_WREGEX_WITH_SRELL
#define SRELL_NO_UNICODE_DATA
#include <srell.hpp>
namespace EpgDBRegex = srell;
#else
#include <regex>
namespace EpgDBRegex = std;
#endif
#endif
#if !defined(EPGDB_STD_WREGEX) && defined(_WIN32) || defined(EPGDB_VBSCRIPT_REGEXP)
#include <objbase.h>
#include <oleauto.h>
#include "RegExp.h"
#endif

class CEpgDBManager
{
public:
	CEpgDBManager();
	~CEpgDBManager();

#ifdef _WIN32
	//使用する正規表現エンジンはオブジェクト初回生成時かこのメソッドの初回呼び出し時に決まる
	static bool IsVBScriptRegExpUsed();
#endif

	void SetArchivePeriod(int periodSec);

	//同期的に呼び出すこと
	void ReloadEpgData(bool foreground = false);
	//同期的に呼び出すこと
	bool IsLoadingData();
	//同期的に呼び出すこと
	void CancelLoadData();

	bool IsInitialLoadingDataDone() const { return this->initialLoadDone; }

	void SearchEpg(const EPGDB_SEARCH_KEY_INFO* keys, size_t keysSize, LONGLONG enumStart, LONGLONG enumEnd,
	               wstring* findKey, const std::function<void(const EPGDB_EVENT_INFO*, wstring*)>& enumProc) const;

	void SearchArchiveEpg(const EPGDB_SEARCH_KEY_INFO* keys, size_t keysSize, LONGLONG enumStart, LONGLONG enumEnd, bool deletableBeforeEnumDone,
	                      wstring* findKey, const std::function<void(const EPGDB_EVENT_INFO*, wstring*)>& enumProc) const;

	bool GetServiceList(vector<EPGDB_SERVICE_INFO>* list) const;

	pair<LONGLONG, LONGLONG> GetEventMinMaxTime(LONGLONG keyMask, LONGLONG key) const {
		CRefLock lock(&this->epgMapRefLock);
		return GetEventMinMaxTimeProc(keyMask, key, false);
	}

	bool EnumEventInfo(LONGLONG* keys, size_t keysSize, LONGLONG enumStart, LONGLONG enumEnd,
	                   const std::function<void(const EPGDB_EVENT_INFO*, const EPGDB_SERVICE_INFO*)>& enumProc) const {
		CRefLock lock(&this->epgMapRefLock);
		return EnumEventInfoProc(keys, keysSize, enumStart, enumEnd, enumProc, false);
	}

	//P = [](const map<LONGLONG, EPGDB_SERVICE_EVENT_INFO>&) -> void
	template<class P>
	bool EnumEventAll(P enumProc) const {
		CRefLock lock(&this->epgMapRefLock);
		if( this->epgMap.empty() ){
			return false;
		}
		enumProc(this->epgMap);
		return true;
	}

	pair<LONGLONG, LONGLONG> GetArchiveEventMinMaxTime(LONGLONG keyMask, LONGLONG key) const;

	void EnumArchiveEventInfo(LONGLONG* keys, size_t keysSize, LONGLONG enumStart, LONGLONG enumEnd, bool deletableBeforeEnumDone,
	                          const std::function<void(const EPGDB_EVENT_INFO*, const EPGDB_SERVICE_INFO*)>& enumProc) const;

	bool SearchEpg(
		WORD ONID,
		WORD TSID,
		WORD SID,
		WORD EventID,
		EPGDB_EVENT_INFO* result
		) const;

	bool SearchEpg(
		WORD ONID,
		WORD TSID,
		WORD SID,
		LONGLONG startTime,
		DWORD durationSec,
		EPGDB_EVENT_INFO* result
		) const;

	bool SearchServiceName(
		WORD ONID,
		WORD TSID,
		WORD SID,
		wstring& serviceName
		) const;

	static void ConvertSearchText(wstring& str);

#if !defined(EPGDB_STD_WREGEX) && defined(_WIN32) || defined(EPGDB_VBSCRIPT_REGEXP)
	static void ComRelease(IUnknown* p) { p->Release(); }

	typedef std::unique_ptr<OLECHAR, decltype(&SysFreeString)> OleCharPtr;
#endif

	struct RegExpContainer {
		bool regExpFlag;
#ifndef EPGDB_VBSCRIPT_REGEXP
		EpgDBRegex::wregex stdRegex;
#endif
#if !defined(EPGDB_STD_WREGEX) && defined(_WIN32) || defined(EPGDB_VBSCRIPT_REGEXP)
		std::unique_ptr<IRegExp, decltype(&ComRelease)> vbRegExp;
		RegExpContainer() : regExpFlag(false), vbRegExp(nullptr, ComRelease) {}
#else
		RegExpContainer() : regExpFlag(false) {}
#endif
	};

private:
	struct SEARCH_CONTEXT {
		bool caseFlag;
		DWORD chkDurationMinSec;
		DWORD chkDurationMaxSec;
		vector<vector<pair<wstring, RegExpContainer>>> andKeyList;
		vector<pair<wstring, RegExpContainer>> notKeyList;
		const EPGDB_SEARCH_KEY_INFO* key;
		wstring targetWord;
		vector<int> distForFind;
	};

	class CRefLock
	{
	public:
		CRefLock(pair<int, std::recursive_mutex*>* ref_) : ref(ref_) {
			lock_recursive_mutex lock(*ref->second);
			++ref->first;
		}
		~CRefLock() {
			lock_recursive_mutex lock(*ref->second);
			--ref->first;
		}
	private:
		pair<int, std::recursive_mutex*>* ref;
	};

	mutable std::recursive_mutex epgMapLock;
	mutable pair<int, std::recursive_mutex*> epgMapRefLock;

	std::thread loadThread;
	std::atomic_bool loadStop;
	bool loadForeground;
	std::atomic_bool initialLoadDone;
	int archivePeriodSec;

	//これらデータベースの読み取りにかぎりepgMapRefLockでアクセスできる。LoadThread以外では変更できない
	map<LONGLONG, EPGDB_SERVICE_EVENT_INFO> epgMap;
	map<LONGLONG, EPGDB_SERVICE_EVENT_INFO> epgArchive;
	vector<vector<LONGLONG>> epgOldIndexCache;

	static bool EnumEpgInfoListProc(DWORD epgInfoListSize, EPG_EVENT_INFO* epgInfoList, EPGDB_SERVICE_EVENT_INFO& item);
	static void LoadThread(CEpgDBManager* sys);

	static bool InitializeSearchContext(SEARCH_CONTEXT& ctx, vector<LONGLONG>& enumServiceKey, const EPGDB_SEARCH_KEY_INFO* key);
	static bool IsMatchEvent(SEARCH_CONTEXT* ctxs, size_t ctxsSize, const EPGDB_EVENT_INFO* itrEvent, wstring* findKey);
	static bool IsEqualContent(const vector<EPGDB_CONTENT_DATA>& searchKey, const vector<EPGDB_CONTENT_DATA>& eventData);
	static bool IsInDateTime(const vector<EPGDB_SEARCH_DATE_INFO>& dateList, const SYSTEMTIME& time);
	static bool FindKeyword(const vector<pair<wstring, RegExpContainer>>& keyList, const EPGDB_EVENT_INFO& info, wstring& word,
	                        vector<int>& dist, bool caseFlag, bool aimai, bool andFlag, wstring* findKey = nullptr);
	static bool FindLikeKeyword(const wstring& key, size_t keyPos, const wstring& word, vector<int>& dist, bool caseFlag);
	static void AddKeyword(vector<pair<wstring, RegExpContainer>>& keyList, wstring key, bool caseFlag, bool regExp, bool titleOnly);
	pair<LONGLONG, LONGLONG> GetEventMinMaxTimeProc(LONGLONG keyMask, LONGLONG key, bool archive) const;
	bool EnumEventInfoProc(LONGLONG* keys, size_t keysSize, LONGLONG enumStart, LONGLONG enumEnd,
	                       const std::function<void(const EPGDB_EVENT_INFO*, const EPGDB_SERVICE_INFO*)>& enumProc, bool archive) const;
};

