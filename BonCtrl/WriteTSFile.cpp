#include "stdafx.h"
#include "WriteTSFile.h"

#include "../Common/PathUtil.h"
#include "../Common/TimeUtil.h"
#ifdef _WIN32
#include <objbase.h>
#endif

CWriteTSFile::CWriteTSFile(void)
{
	this->overWriteFlag = false;
	this->createSize = 0;
	this->subRecFlag = false;
	this->writeTotalSize = 0;
	this->maxBuffCount = -1;
}

CWriteTSFile::~CWriteTSFile(void)
{
	EndSave();
}

//ファイル保存を開始する
//戻り値：
// true（成功）、false（失敗）
//引数：
// fileName				[IN]保存ファイルパス
// overWriteFlag		[IN]同一ファイル名存在時に上書きするかどうか（true：する、false：しない）
// createSize			[IN]ファイル作成時にディスクに予約する容量
// saveFolder			[IN]使用するフォルダ一覧
// saveFolderSub		[IN]HDDの空きがなくなった場合に一時的に使用するフォルダ
// maxBuffCount			[IN]出力バッファ上限
bool CWriteTSFile::StartSave(
	const wstring& fileName,
	bool overWriteFlag_,
	ULONGLONG createSize_,
	const vector<REC_FILE_SET_INFO>& saveFolder,
	const vector<wstring>& saveFolderSub_,
	int maxBuffCount_
)
{
	if( saveFolder.size() == 0 ){
		AddDebugLog(L"CWriteTSFile::StartSave Err saveFolder 0");
		return false;
	}
	
	if( this->outThread.joinable() == false ){
		this->fileList.clear();
		this->mainSaveFilePath = L"";
		this->overWriteFlag = overWriteFlag_;
		this->createSize = createSize_;
		this->maxBuffCount = maxBuffCount_;
		this->writeTotalSize = 0;
		this->subRecFlag = false;
		this->writeFailed = false;
		this->saveFolderSub = saveFolderSub_;
		for( size_t i=0; i<saveFolder.size(); i++ ){
			this->fileList.emplace_back(new SAVE_INFO);
			SAVE_INFO& item = *this->fileList.back();
			item.freeChk = false;
			item.writePlugIn = saveFolder[i].writePlugIn;
			if( item.writePlugIn.size() == 0 ){
				item.writePlugIn = L"Write_Default" EDCB_LIB_EXT;
			}
			item.recFolder = saveFolder[i].recFolder;
			item.recFileName = saveFolder[i].recFileName;
			if( item.recFileName.size() == 0 ){
				item.recFileName = fileName;
			}
		}

		//受信スレッド起動
		this->outStopState = 2;
		this->outStopEvent.Reset();
		this->outThread = std::thread(OutThread, this);
		//保存開始まで待つ
		this->outStopEvent.WaitOne();
		//停止状態(1)でなければ開始状態(0)に移す
		if( this->outStopState != 1 ){
			this->outStopState = 0;
			return true;
		}
		this->outThread.join();
	}

	AddDebugLog(L"CWriteTSFile::StartSave Err 1");
	return false;
}

//ファイル保存を終了する
//戻り値：
// true（成功）、false（失敗）
//引数：
// subRecFlag			[OUT]成功のとき、サブ録画が発生したかどうか
bool CWriteTSFile::EndSave(bool* subRecFlag_)
{
	if( this->outThread.joinable() ){
		this->outStopState = 1;
		this->outStopEvent.Set();
		this->outThread.join();
		if( subRecFlag_ ){
			*subRecFlag_ = this->subRecFlag;
		}
		this->tsBuffList.clear();
		this->tsFreeList.clear();
		return !this->writeFailed;
	}
	return false;
}

//出力用TSデータを送る
//戻り値：
// true（成功）、false（失敗）
//引数：
// data		[IN]TSデータ
// size		[IN]dataのサイズ
bool CWriteTSFile::AddTSBuff(
	BYTE* data,
	DWORD size
	)
{
	if( data == nullptr || size == 0 || this->outThread.joinable() == false ){
		return false;
	}

	{
		lock_recursive_mutex lock(this->outThreadLock);
		while( size != 0 ){
			if( this->tsFreeList.empty() ){
				//バッファを増やす
				if( this->maxBuffCount > 0 && this->tsBuffList.size() > (size_t)this->maxBuffCount ){
					AddDebugLog(L"★writeBuffList MaxOver");
					for( auto itr = this->tsBuffList.begin(); itr != this->tsBuffList.end(); (itr++)->clear() );
					this->tsFreeList.splice(this->tsFreeList.end(), this->tsBuffList);
				}else{
					this->tsFreeList.emplace_back();
					this->tsFreeList.back().reserve(48128);
				}
			}
			DWORD insertSize = min(48128 - (DWORD)this->tsFreeList.front().size(), size);
			this->tsFreeList.front().insert(this->tsFreeList.front().end(), data, data + insertSize);
			if( this->tsFreeList.front().size() == 48128 ){
				this->tsBuffList.splice(this->tsBuffList.end(), this->tsFreeList, this->tsFreeList.begin());
			}
			data += insertSize;
			size -= insertSize;
		}
	}
	return true;
}

#ifdef _WIN32
bool CWriteTSFile::IsNetworkPath(const wstring& path)
{
	return path.compare(0, 2, L"\\\\") == 0 || path.compare(0, 2, L"//") == 0 ||
	       GetDriveTypeW(fs_path(path).root_path().c_str()) == DRIVE_REMOTE;
}

//共有への書き込みが戻らなくても、別の出力先で録画を続けられるようにする
//プラグインの生成から解放までは同じスレッドで行う
struct CWriteTSFile::NETWORK_WRITER
{
	struct STATE {
		std::unique_ptr<SAVE_INFO> file;
		CAutoResetEvent request;
		CAutoResetEvent done;
		std::atomic_bool quit{false};
		vector<BYTE> data;
		DWORD written;
		bool finish;
		bool ok;
	};
	std::shared_ptr<STATE> state = std::make_shared<STATE>();
	std::thread thread;
	bool busy = true;

	template<class T>
	explicit NETWORK_WRITER(T start)
	{
		thread = std::thread([p = state, start]() {
			p->file = start();
			p->done.Set();
			for(;;){
				p->request.WaitOne();
				if( p->quit ){
					break;
				}
				p->written = 0;
				p->ok = p->data.empty() || p->file->writeUtil.Write(p->data.data(), (DWORD)p->data.size(), &p->written);
				if( p->finish && !p->file->writeUtil.Stop() ){
					//最終ブロックが内部バッファに残ったので再送する
					p->written = 0;
					p->ok = false;
				}
				p->done.Set();
			}
			p->file.reset();
		});
	}

	bool Wait(DWORD timeout)
	{
		busy = !state->done.WaitOne(timeout);
		return !busy;
	}

	~NETWORK_WRITER()
	{
		state->quit = true;
		state->request.Set();
		if( busy ){
			thread.detach();
		}else{
			thread.join();
		}
	}
};
#endif

void CWriteTSFile::OutThread(CWriteTSFile* sys)
{
#ifdef _WIN32
	//プラグインがCOMを利用するかもしれないため
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
#endif

	bool emptyFlag = true;
	auto start = [&](size_t i) {
		if( sys->fileList[i]->writeUtil.Initialize(
#ifdef EDCB_LIB_ROOT
		        fs_path(EDCB_LIB_ROOT)
#else
		        GetModulePath().replace_filename(L"Write")
#endif
		        .append(sys->fileList[i]->writePlugIn).native()) == false ){
			AddDebugLog(L"CWriteTSFile::StartSave Err 3");
			sys->fileList[i].reset();
		}else{
			fs_path recFolder = sys->fileList[i]->recFolder;
			//空き容量をあらかじめチェック
			LONGLONG freeBytes = UtilGetStorageFreeBytes(recFolder);
			bool isMainUnknownOrFree = (freeBytes < 0 || freeBytes > (LONGLONG)sys->createSize + FREE_FOLDER_MIN_BYTES);
			if( isMainUnknownOrFree == false ){
				//空きのあるサブフォルダを探してみる
				vector<wstring>::iterator itrFree = std::find_if(sys->saveFolderSub.begin(), sys->saveFolderSub.end(),
					[&](const wstring& a) { return UtilComparePath(a.c_str(), recFolder.c_str()) &&
					                               UtilGetStorageFreeBytes(a) > (LONGLONG)sys->createSize + FREE_FOLDER_MIN_BYTES; });
				if( itrFree != sys->saveFolderSub.end() ){
					sys->subRecFlag = true;
					recFolder = *itrFree;
				}
			}
			//開始
			bool startRes = sys->fileList[i]->writeUtil.Start(fs_path(recFolder).append(sys->fileList[i]->recFileName).c_str(),
			                                                  sys->overWriteFlag, sys->createSize);
			if( startRes == false ){
				AddDebugLog(L"CWriteTSFile::StartSave Err 2");
				//エラー時サブフォルダでリトライ
				if( isMainUnknownOrFree ){
					vector<wstring>::iterator itrFree = std::find_if(sys->saveFolderSub.begin(), sys->saveFolderSub.end(),
						[&](const wstring& a) { return UtilComparePath(a.c_str(), recFolder.c_str()) &&
						                               UtilGetStorageFreeBytes(a) > (LONGLONG)sys->createSize + FREE_FOLDER_MIN_BYTES; });
					if( itrFree != sys->saveFolderSub.end() ){
						sys->subRecFlag = true;
						recFolder = *itrFree;
						startRes = sys->fileList[i]->writeUtil.Start(fs_path(recFolder).append(sys->fileList[i]->recFileName).c_str(),
						                                             sys->overWriteFlag, sys->createSize);
					}
				}
			}
			if( startRes == false ){
				sys->fileList[i].reset();
			}else{
				sys->fileList[i]->recFolder = recFolder.native();
				if( i == 0 ){
					DWORD saveFilePathSize = 0;
					if( sys->fileList[i]->writeUtil.GetSavePath(nullptr, &saveFilePathSize) && saveFilePathSize > 0 ){
						vector<WCHAR> saveFilePath(saveFilePathSize);
						if( sys->fileList[i]->writeUtil.GetSavePath(saveFilePath.data(), &saveFilePathSize) ){
							sys->mainSaveFilePath = saveFilePath.data();
						}
					}
				}
				sys->fileList[i]->freeChk = emptyFlag;
				emptyFlag = false;
			}
		}
		return std::move(sys->fileList[i]);
	};
#ifdef _WIN32
	std::unique_ptr<NETWORK_WRITER> writer;
	size_t networkIndex = 0;
	DWORD bufferSize = 0;
#endif
	for( size_t i=0; i<sys->fileList.size(); i++ ){
#ifdef _WIN32
		if( emptyFlag && UtilComparePath(sys->fileList[i]->writePlugIn.c_str(), L"Write_Default" EDCB_LIB_EXT) == 0 &&
		    IsNetworkPath(sys->fileList[i]->recFolder) ){
			//開始処理が済んだあとはワーカースレッドからsysを参照しない
			networkIndex = i;
			writer.reset(new NETWORK_WRITER([&]() { return start(i); }));
			writer->Wait(INFINITE);
			if( !writer->state->file ){
				writer.reset();
			}else{
				fs_path ini = GetModulePath().replace_filename(L"Write").append(writer->state->file->writePlugIn).concat(L".ini");
				bufferSize = GetPrivateProfileInt(L"SET", L"Size", 770048, ini.c_str());
			}
			continue;
		}
#endif
		sys->fileList[i] = start(i);
	}
	if( emptyFlag ){
		AddDebugLog(L"CWriteTSFile::StartSave Err fileList 0");
#ifdef _WIN32
		CoUninitialize();
#endif
		sys->outStopState = 1;
		sys->outStopEvent.Set();
		return;
	}
	sys->outStopEvent.Set();
	//中間状態(2)でなくなるまで待つ
	for( ; sys->outStopState == 2; SleepForMsec(100) );
	std::list<vector<BYTE>> data;

#ifdef _WIN32
	bool split = false;
	vector<BYTE> pending;
	LONGLONG position = 0;
	map<wstring, std::unique_ptr<NETWORK_WRITER>> opening;
	DWORD tick = writer ? GetU32Tick() : 0;
	DWORD writeTime = 0;
	LONGLONG written = 0;
	size_t previous = 0;
	bool delayed = false;
	bool error = false;
	auto writeNetwork = [&](const vector<BYTE>& block, bool stopping) {
		if( !writer ){
			return;
		}
		SAVE_INFO* file = writer->state->file.get();
		bool last = block.empty();
		pending.insert(pending.end(), block.begin(), block.end());
		//Write_Defaultが内部に残さず直接出力する単位で渡し、確定までは再送できるようにする
		if( last ? error && pending.empty() : pending.size() <= bufferSize ){
			return;
		}
		size_t count;
		{
			lock_recursive_mutex lock(sys->outThreadLock);
			count = sys->tsBuffList.size();
		}
		auto nearLimit = [&](size_t queued) {
			return sys->maxBuffCount > 0 && queued * 4 >= (size_t)sys->maxBuffCount * 3;
		};
		//上限に近づいているか、未出力分の書き出しに20秒以上かかる状態が2回続いたら退避を試す
		//複製先の処理時間を含めず、退避先が遅くても元のフォルダに戻らない
		bool slow = !split && !stopping && nearLimit(count) && count > previous && writeTime > 0;
		if( !split && !last && GetU32Tick() - tick >= 5000 ){
			bool behind = (stopping || count > previous) && count * 48128ULL * writeTime > written * 20000ULL;
			slow = slow || (delayed && behind);
			delayed = behind;
			previous = count;
			tick = GetU32Tick();
			writeTime = 0;
			written = 0;
		}
		DWORD requestTick = 0;
		vector<wstring> tried;
		do{
			if( !slow && !error ){
				auto& p = *writer->state;
				if( !writer->busy ){
					requestTick = GetU32Tick();
					p.data.swap(pending);
					p.finish = last && p.data.size() <= bufferSize;
					writer->busy = true;
					p.request.Set();
				}
				DWORD before = GetU32Tick();
				bool done = writer->Wait(sys->maxBuffCount > 0 && !split ? 250 : 10000);
				writeTime += GetU32Tick() - before;
				if( done ){
					p.data.swap(pending);
					pending.erase(pending.begin(), pending.begin() + p.written);
					position += p.written;
					written += p.written;
					if( networkIndex == 0 && !split && !stopping ){
						lock_recursive_mutex lock(sys->outThreadLock);
						sys->writeTotalSize = position;
					}
					if( p.ok && (p.written || pending.empty()) ){
						if( split && p.written ){
							sys->subRecFlag = true;
						}
						if( !last || (p.finish && pending.empty()) ){
							break;
						}
						continue;
					}
					error = true;
				}else{
					//上限があるときはバッファが破棄される前に退避を試す
					DWORD timeout = sys->outStopState == 1 ? 10000 : 20000;
					if( sys->maxBuffCount > 0 && !split ){
						lock_recursive_mutex lock(sys->outThreadLock);
						if( nearLimit(sys->tsBuffList.size()) ){
							timeout = 0;
						}
					}
					if( (split && sys->outStopState != 1) || GetU32Tick() - requestTick < timeout ){
						continue;
					}
					if( p.data.empty() ){
						//書き込み済みでファイルを閉じる処理だけが戻らない
						sys->writeFailed = true;
						break;
					}
					requestTick = GetU32Tick();
				}
			}
			slow = false;
			//書けている出力は次を開けるまで手放さない。エラー時のみ最後に同じフォルダで別名を試す
			bool openingFolder = false;
			vector<wstring> folders;
			for( const wstring& folder : sys->saveFolderSub ){
				if( UtilComparePath(folder.c_str(), file->recFolder.c_str()) ){
					folders.push_back(folder);
				}
			}
			if( error ){
				folders.push_back(file->recFolder);
			}else{
				//同じ共有サーバーの別フォルダも遅れている可能性がある
				fs_path root = fs_path(file->recFolder).root_name();
				std::stable_partition(folders.begin(), folders.end(), [&](const wstring& folder) {
					return UtilComparePath(fs_path(folder).root_name().c_str(), root.c_str()) != 0;
				});
			}
			//退避先の数だけ待つと、同時出力のバッファまであふれてしまう
			bool copying = std::any_of(sys->fileList.begin(), sys->fileList.end(), [](const auto& item) { return item != nullptr; });
			DWORD startTick = GetU32Tick();
			auto waitTime = [&]() -> DWORD {
				if( !copying ){
					return 2000;
				}
				lock_recursive_mutex lock(sys->outThreadLock);
				DWORD limit = nearLimit(sys->tsBuffList.size()) ? 250 : 2000;
				DWORD elapsed = GetU32Tick() - startTick;
				return elapsed < limit ? limit - elapsed : 0;
			};
			for( const wstring& folder : folders ){
				if( !fs_path(folder).is_absolute() || std::find(tried.begin(), tried.end(), folder) != tried.end() ){
					continue;
				}
				auto& next = opening[folder];
				if( !next ){
					next.reset(new NETWORK_WRITER([folder, name = file->recFileName, plugin = file->writePlugIn]() {
						std::unique_ptr<SAVE_INFO> info(new SAVE_INFO);
						info->recFolder = folder;
						info->recFileName = name;
						info->writePlugIn = plugin;
						if( UtilGetStorageFreeBytes(folder) <= FREE_FOLDER_MIN_BYTES ||
						    !info->writeUtil.Initialize(GetModulePath().replace_filename(L"Write").append(plugin).native()) ||
						    !info->writeUtil.Start(fs_path(folder).append(name).c_str(), false, 0) ){
							info.reset();
						}
						return info;
					}));
				}
				if( !next->Wait(waitTime()) ){
					openingFolder = true;
					continue;
				}
				if( !next->state->file ){
					next.reset();
					continue;
				}
				if( writer->busy ){
					pending = writer->state->data;
				}else if( !error ){
					writer->state->data.clear();
					writer->state->finish = true;
					writer->state->request.Set();
					writer->Wait(waitTime());
				}
				AddDebugLogFormat(L"CWriteTSFile: offset %lld, next folder %ls", position, folder.c_str());
				writer = std::move(next);
				file = writer->state->file.get();
				tried.push_back(folder);
				position = 0;
				error = false;
				split = true;
				break;
			}
			if( error && openingFolder && !copying && sys->outStopState == 0 ){
				continue;
			}
			if( error || (writer->busy && copying) ){
				//全候補で失敗したら従来どおり次のデータで再試行する。同時出力は止めない
				sys->writeFailed = true;
				pending.clear();
				if( copying || sys->outStopState == 1 ){
					writer.reset();
				}
				break;
			}
		}while( true );
	};
#endif
	while( sys->outStopState == 0 ){
		//バッファからデータ取り出し
		{
			lock_recursive_mutex lock(sys->outThreadLock);
			if( data.empty() == false ){
				//返却
				data.front().clear();
				sys->tsFreeList.splice(sys->tsFreeList.end(), data);
			}
			if( sys->tsBuffList.empty() == false ){
				data.splice(data.end(), sys->tsBuffList, sys->tsBuffList.begin());
			}
		}

		if( data.empty() == false ){
#ifdef _WIN32
			writeNetwork(data.front(), false);
#endif
			DWORD dataSize = (DWORD)data.front().size();
			for( size_t i=0; i<sys->fileList.size(); i++ ){
				{
					if( sys->fileList[i] ){
						DWORD write = 0;
						if( sys->fileList[i]->writeUtil.Write(data.front().data(), dataSize, &write) == false ){
							//空きがなくなった
							if( i == 0 ){
								lock_recursive_mutex lock(sys->outThreadLock);
								if( sys->writeTotalSize >= 0 ){
									//出力サイズの加算を停止する
									sys->writeTotalSize = -(sys->writeTotalSize + 1);
								}
							}
							sys->fileList[i]->writeUtil.Stop();

							if( sys->fileList[i]->freeChk ){
								//次の空きを探す
								vector<wstring>::iterator itrFree = std::find_if(sys->saveFolderSub.begin(), sys->saveFolderSub.end(),
									[](const wstring& a) { return UtilGetStorageFreeBytes(a) > FREE_FOLDER_MIN_BYTES; });
								if( itrFree != sys->saveFolderSub.end() ){
									//開始
									if( sys->fileList[i]->writeUtil.Start(fs_path(*itrFree).append(sys->fileList[i]->recFileName).c_str(),
									                                      sys->overWriteFlag, 0) == false ){
										//失敗したので終わり
										sys->fileList[i].reset();
									}else{
										sys->subRecFlag = true;

										if( dataSize > write ){
											sys->fileList[i]->writeUtil.Write(data.front().data()+write, dataSize-write, &write);
										}
									}
								}
							}else{
								//失敗したので終わり
								sys->fileList[i].reset();
							}
						}else{
							//原作では成否にかかわらずwriteTotalSizeにdataSizeを加算しているが
							//出力サイズの利用ケース的にはmainSaveFilePathと一致させないとおかしいと思うので、そのように変更した
							if( i == 0 ){
								lock_recursive_mutex lock(sys->outThreadLock);
								if( sys->writeTotalSize >= 0 ){
									sys->writeTotalSize += dataSize;
								}
							}
						}
					}
				}
			}
		}else{
			//TODO: 厳密にはメッセージをディスパッチすべき(スレッド内で単純なCOMオブジェクトを扱う限りは(多分)問題ない)
			sys->outStopEvent.WaitOne(100);
		}
	}

	//残っているバッファを書き出し
	{
		lock_recursive_mutex lock(sys->outThreadLock);
		if( sys->tsFreeList.empty() == false && sys->tsFreeList.front().empty() == false ){
			sys->tsBuffList.splice(sys->tsBuffList.end(), sys->tsFreeList, sys->tsFreeList.begin());
		}
		while( sys->tsBuffList.empty() == false ){
#ifdef _WIN32
			writeNetwork(sys->tsBuffList.front(), true);
#endif
			for( size_t i=0; i<sys->fileList.size(); i++ ){
				if( sys->fileList[i] ){
					DWORD write = 0;
					sys->fileList[i]->writeUtil.Write(sys->tsBuffList.front().data(), (DWORD)sys->tsBuffList.front().size(), &write);
				}
			}
			sys->tsBuffList.pop_front();
		}
	}
#ifdef _WIN32
	writeNetwork({}, true);
	writer.reset();
#endif
	for( size_t i=0; i<sys->fileList.size(); i++ ){
		if( sys->fileList[i] ){
			sys->fileList[i]->writeUtil.Stop();
			sys->fileList[i].reset();
		}
	}

#ifdef _WIN32
	CoUninitialize();
#endif
}

//録画中のファイルのファイルパスを取得する
//戻り値：
// ファイルパス
wstring CWriteTSFile::GetSaveFilePath()
{
	return this->mainSaveFilePath;
}

//録画中のファイルの出力サイズを取得する
//戻り値：
// 出力サイズ
LONGLONG CWriteTSFile::GetRecWriteSize()
{
	lock_recursive_mutex lock(this->outThreadLock);
	return this->writeTotalSize < 0 ? -(this->writeTotalSize + 1) : this->writeTotalSize;
}
