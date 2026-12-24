#include "recognizer-worker.h"
#include "npu-engine.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QElapsedTimer>
#include <QThread>
#include <whisper.h>
#include <ggml-backend.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#include <vector>
#include <iostream>
#include <string>
#include <memory>

namespace {
struct Pcm { std::vector<float> samples; QString error; };

uint16_t u16(const QByteArray &b, qsizetype p) { return uint16_t(uint8_t(b[p])) | (uint16_t(uint8_t(b[p+1])) << 8); }
uint32_t u32(const QByteArray &b, qsizetype p) { return uint32_t(u16(b,p)) | (uint32_t(u16(b,p+2)) << 16); }

Pcm readWav(const QString &path)
{
    Pcm result;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { result.error = QStringLiteral("не удалось открыть WAV"); return result; }
    const QByteArray b = f.readAll();
    if (b.size() < 12 || b.mid(0,4) != "RIFF" || b.mid(8,4) != "WAVE") { result.error = QStringLiteral("неверный RIFF/WAVE"); return result; }
    bool fmt = false, data = false;
    uint16_t format = 0, channels = 0, bits = 0, align = 0;
    uint32_t rate = 0, dataSize = 0;
    qsizetype dataOffset = -1;
    qsizetype p = 12;
    while (p + 8 <= b.size()) {
        const uint32_t n = u32(b,p+4);
        const qsizetype body = p + 8;
        if (n > uint32_t(b.size() - body)) { result.error = QStringLiteral("обрезанный WAV-чанк"); return result; }
        if (b.mid(p,4) == "fmt ") {
            if (n < 16) { result.error = QStringLiteral("неверный WAV fmt"); return result; }
            format=u16(b,body); channels=u16(b,body+2); rate=u32(b,body+4); align=u16(b,body+12); bits=u16(b,body+14); fmt=true;
        } else if (b.mid(p,4) == "data" && !data) { data=true; dataSize=n; dataOffset=body; }
        p = body + n + (n & 1);
    }
    if (!fmt || !data || format != 1 || channels != 1 || rate != 16000 || bits != 16 || align != 2 || (dataSize & 1)) {
        result.error = QStringLiteral("ожидается PCM WAV 16 kHz mono s16le"); return result;
    }
    if (dataOffset < 0 || dataOffset + dataSize > b.size()) { result.error = QStringLiteral("обрезан WAV data"); return result; }
    result.samples.resize(dataSize/2);
    for (size_t i=0;i<result.samples.size();++i) {
        const int16_t sample = int16_t(u16(b,dataOffset + qsizetype(i*2)));
        result.samples[i] = float(sample) / 32768.0f;
    }
    return result;
}

struct Progress { uint64_t generation; QString request; };
void progressCallback(struct whisper_context *, struct whisper_state *, int percent, void *user)
{
    auto *p = static_cast<Progress *>(user);
    QJsonObject o{{"protocol",1},{"type","progress"},{"generation",double(p->generation)},
                  {"requestId",p->request},{"percent",qBound(0,percent,100)}};
    const QByteArray line = QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(line.constData(),1,size_t(line.size()),stdout); std::fflush(stdout);
}
void send(const QJsonObject &o) { const QByteArray b=QJsonDocument(o).toJson(QJsonDocument::Compact)+ '\n'; std::fwrite(b.constData(),1,size_t(b.size()),stdout); std::fflush(stdout); }
QJsonObject base(const QString &type, uint64_t generation) { return {{"protocol",1},{"type",type},{"generation",double(generation)}}; }

struct AudioSpan {
    int64_t compactStart;
    int64_t sourceStart;
    int64_t length;
};

QString formatTime(double seconds)
{
    const qint64 ms=qRound64(seconds*1000);
    return QStringLiteral("%1:%2:%3.%4")
        .arg(ms/3600000,2,10,QLatin1Char('0'))
        .arg(ms/60000%60,2,10,QLatin1Char('0'))
        .arg(ms/1000%60,2,10,QLatin1Char('0'))
        .arg(ms%1000,3,10,QLatin1Char('0'));
}

double sourceTime(const std::vector<AudioSpan> &spans,double seconds,bool end)
{
    // Начало на стыке относится к следующему интервалу, конец к предыдущему.
    const auto sample=qRound64(qMax(0.0,seconds)*16000);
    const auto span=std::lower_bound(spans.begin(),spans.end(),sample,[end](const AudioSpan &item,qint64 pos){
        const auto limit=item.compactStart+item.length;
        return end?limit<pos:limit<=pos;
    });
    if(span==spans.end())return (spans.back().sourceStart+spans.back().length)/16000.0;
    return (span->sourceStart+qMax<int64_t>(0,sample-span->compactStart))/16000.0;
}

bool sentenceEnded(const QString &text)
{
    QString tail=text.trimmed();
    const QString closing=QStringLiteral("\"'»”’)]}）】」』");
    while(!tail.isEmpty()&&closing.contains(tail.back()))tail.chop(1);
    return !tail.isEmpty()&&QStringLiteral(".!?…。？！").contains(tail.back());
}

bool writeTimedText(const QString &path,const QJsonArray &segments,const std::vector<AudioSpan> &spans,
                    double offset,QString &error)
{
    if(segments.isEmpty()||spans.empty()){error=QStringLiteral("Распознаватель не вернул временные метки");return false;}
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly)){error=file.errorString();return false;}
    bool any=false;
    QString phraseText;
    double phraseStart=0,phraseEnd=0;
    auto flush=[&](){
        if(phraseText.isEmpty())return true;
        const QByteArray line=QStringLiteral("[%1–%2] %3\n")
            .arg(formatTime(offset+phraseStart),formatTime(offset+phraseEnd),phraseText).toUtf8();
        if(file.write(line)!=line.size()){error=file.errorString();return false;}
        phraseText.clear();
        any=true;
        return true;
    };
    for(const auto &value:segments) {
        const auto segment=value.toObject();
        const double start=segment.value("start").toDouble(-1);
        const double end=segment.value("end").toDouble(-1);
        if(!std::isfinite(start)||!std::isfinite(end)||start<0||end<start){
            error=QStringLiteral("Некорректная временная метка распознавателя");return false;
        }
        const QString segmentText=segment.value("text").toString().simplified();
        if(segmentText.isEmpty())continue;
        const double from=sourceTime(spans,start,false);
        const double to=qMax(from,sourceTime(spans,end,true));
        if(phraseText.isEmpty())phraseStart=from;
        else phraseText+=QLatin1Char(' ');
        phraseText+=segmentText;
        phraseEnd=to;
        if(sentenceEnded(phraseText)&&!flush())return false;
    }
    if(!flush())return false;
    if(!any){error=QStringLiteral("Разметка распознавания пуста");return false;}
    if(!file.commit()){error=file.errorString();return false;}
    return true;
}

bool speechPcm(whisper_vad_context *vad, const std::vector<float> &input, std::vector<float> &out, QString &error, std::vector<AudioSpan> *spans)
{
    auto vp = whisper_vad_default_params();
    vp.threshold=0.5f; vp.min_speech_duration_ms=100; vp.min_silence_duration_ms=700; vp.speech_pad_ms=0; vp.samples_overlap=0;
    auto *segs=whisper_vad_segments_from_samples(vad,vp,input.data(),int(input.size()));
    if (!segs) { error=QStringLiteral("ошибка анализа VAD"); return false; }
    struct I { int64_t a,b; };
    std::vector<I> intervals;
    const int64_t n=int64_t(input.size());
    for(int i=0;i<whisper_vad_segments_n_segments(segs);++i) {
        const double t0=whisper_vad_segments_get_segment_t0(segs,i), t1=whisper_vad_segments_get_segment_t1(segs,i);
        if(!std::isfinite(t0)||!std::isfinite(t1)||t0<0||t1<=t0) { whisper_vad_free_segments(segs); error=QStringLiteral("некорректные интервалы VAD"); return false; }
        int64_t a=qBound<int64_t>(0,int64_t(std::floor(t0*160.0)),n), b=qBound<int64_t>(0,int64_t(std::ceil(t1*160.0)),n);
        if(b<=a) continue;
        a=qMax<int64_t>(0,a-3200); b=qMin<int64_t>(n,b+3200);
        intervals.push_back({a,b});
    }
    whisper_vad_free_segments(segs);
    std::sort(intervals.begin(),intervals.end(),[](I a,I b){return a.a<b.a||(a.a==b.a&&a.b<b.b);});
    std::vector<I> merged;
    for(auto x:intervals) { if(!merged.empty()&&x.a<=merged.back().b) merged.back().b=qMax(merged.back().b,x.b); else merged.push_back(x); }
    // У последней фразы сохраняем до 800 мс исходного звука после границы
    // Silero: 200 мс добавлены к каждому интервалу выше, ещё 600 мс здесь.
    constexpr int64_t extraTailSamples=9600;
    if(!merged.empty())merged.back().b=qMin(n,merged.back().b+extraTailSamples);
    std::fprintf(stderr,"[vad] input=%zu samples (%.2f s), intervals=%zu\n",input.size(),double(input.size())/16000.0,merged.size());
    for(const I &interval:merged)std::fprintf(stderr,"[vad] interval=[%lld,%lld) samples\n",static_cast<long long>(interval.a),static_cast<long long>(interval.b));
    if(merged.empty()){std::fprintf(stderr,"[vad] output=0 samples (0.00 s)\n");return true;}
    auto append=[&](int64_t start,int64_t end){
        if(end<=start)return;
        if(spans)spans->push_back({int64_t(out.size()),start,end-start});
        out.insert(out.end(),input.begin()+start,input.begin()+end);
    };
    for(size_t i=0;i<merged.size();++i) {
        append(merged[i].a,merged[i].b);
        if(i+1<merged.size()) {
            const int64_t g=merged[i+1].a-merged[i].b, k=qMin<int64_t>(g,3200);
            const int64_t left=(k+1)/2, right=k/2;
            append(merged[i].b,merged[i].b+left);
            append(merged[i+1].a-right,merged[i+1].a);
        }
    }
    std::fprintf(stderr,"[vad] output=%zu samples (%.2f s)\n",out.size(),double(out.size())/16000.0);
    return true;
}

bool decode(whisper_context *ctx, std::vector<float> &samples, const QString &prompt, int threads, Progress *progress, QString &error, QStringList &lines, QJsonArray *segments=nullptr)
{
    auto p=whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    p.strategy=WHISPER_SAMPLING_BEAM_SEARCH; p.greedy.best_of=5; p.beam_search.beam_size=5;
    p.n_threads=qMax(1,threads); p.language="ru"; p.translate=false; p.detect_language=false;
    p.temperature=0; p.temperature_inc=0.2f; p.entropy_thold=2.4f; p.logprob_thold=-1; p.no_speech_thold=0.6f;
    p.print_realtime=false; p.print_progress=false; p.print_timestamps=false; p.print_special=false; p.vad=false;
    const QByteArray promptBytes=prompt.toUtf8();
    p.initial_prompt=promptBytes.isEmpty()?nullptr:promptBytes.constData(); p.carry_initial_prompt=false; p.no_context=true;
    if(progress){p.progress_callback=progressCallback;p.progress_callback_user_data=progress;}
    const int rc=whisper_full(ctx,p,samples.data(),int(samples.size()));
    if(rc!=0) { error=QStringLiteral("whisper_full завершился с кодом %1").arg(rc); return false; }
    const int n=whisper_full_n_segments(ctx);
    for(int i=0;i<n;++i) {
        const QString text=QString::fromUtf8(whisper_full_get_segment_text(ctx,i)).trimmed();
        if(text.isEmpty())continue;
        lines << text;
        if(segments)segments->append(QJsonObject{{"start",whisper_full_get_segment_t0(ctx,i)/100.0},
                                                 {"end",whisper_full_get_segment_t1(ctx,i)/100.0},{"text",text}});
    }
    return true;
}
}

int runRecognizerWorker()
{
    ggml_backend_load_all();
    const pid_t parent=getppid();
    prctl(PR_SET_PDEATHSIG,SIGTERM);
    if(getppid()!=parent)return 1;
    uint64_t generation=0; whisper_context *ctx=nullptr; whisper_vad_context *vad=nullptr;
    QString modelPath, vadPath; bool vadEnabled=false, loaded=false, loadSeen=false, haveJob=false;
    std::unique_ptr<NpuEngine> npu;
    std::string rawLine;
    while(std::getline(std::cin,rawLine)) {
        if(rawLine.empty()) continue;
        const QByteArray line=QByteArray::fromStdString(rawLine);
        QJsonParseError pe; const auto doc=QJsonDocument::fromJson(line,&pe);
        if(pe.error!=QJsonParseError::NoError||!doc.isObject()) { auto o=base("error",generation); o.insert("stage","protocol");o.insert("message","неверный JSON");o.insert("contextUsable",false);send(o);break; }
        const auto o=doc.object(); const QString type=o.value("type").toString();
        if(o.value("protocol").toInt()!=1) break;
        if(type=="shutdown") break;
        if(type=="load") {
            if(loadSeen||loaded||ctx||vad||npu){auto e=base("error",generation);e.insert("stage","protocol");e.insert("message","повторная загрузка в одном worker запрещена");e.insert("contextUsable",false);send(e);break;}
            loadSeen=true;
            const QJsonValue gen=o.value("generation"), model=o.value("modelPath"), vadFlag=o.value("vadEnabled"), vadModel=o.value("vadModelPath");
            if(!gen.isDouble()||gen.toDouble()<1||std::floor(gen.toDouble())!=gen.toDouble()||gen.toDouble()>9007199254740991.0||!model.isString()||!QDir::isAbsolutePath(model.toString())||!vadFlag.isBool()||!vadModel.isString()||(vadFlag.toBool()&&!QDir::isAbsolutePath(vadModel.toString()))){auto e=base("error",generation);e.insert("stage","protocol");e.insert("message","неверные поля load");e.insert("contextUsable",false);send(e);break;}
            generation=uint64_t(gen.toDouble()); modelPath=model.toString(); vadEnabled=vadFlag.toBool(); vadPath=vadEnabled?vadModel.toString():QString();
            if(o.contains("useGpu")&&!o.value("useGpu").isBool()) {
                auto e=base("error",generation);e.insert("stage","protocol");e.insert("message","неверное поле useGpu");e.insert("contextUsable",false);send(e);break;
            }
            bool useGpu=false;
            const QString backend=o.value("backend").toString(QStringLiteral("auto"));
            const bool gigaam=backend==QStringLiteral("gigaam-cpu")||
                backend==QStringLiteral("gigaam-gpu")||backend==QStringLiteral("gigaam-npu");
            if((backend==QStringLiteral("auto")||backend==QStringLiteral("gpu"))&&o.value("useGpu").toBool(true)) {
                for(size_t i=0;i<ggml_backend_dev_count();++i) {
                    const auto type=ggml_backend_dev_type(ggml_backend_dev_get(i));
                    if(type==GGML_BACKEND_DEVICE_TYPE_GPU||type==GGML_BACKEND_DEVICE_TYPE_IGPU) {useGpu=true;break;}
                }
            }
            if(backend!=QStringLiteral("auto")&&backend!=QStringLiteral("npu")&&
               backend!=QStringLiteral("cpu")&&backend!=QStringLiteral("gpu")&&!gigaam) {
                auto e=base("error",generation);e.insert("stage","protocol");e.insert("message","неизвестный backend");e.insert("contextUsable",false);send(e);break;
            }
            QElapsedTimer timer;timer.start(); auto cp=whisper_context_default_params();cp.use_gpu=useGpu;
            QString failure;
            if(backend==QStringLiteral("npu")) {
                npu=std::make_unique<NpuEngine>();
                const QString env=o.value("npuEnv").toString(defaultNpuEnv());
                if(!npu->load(env,o.value("npuModelPath").toString(),failure)&&failure.isEmpty())failure=QStringLiteral("Не удалось запустить OpenVINO NPU. Выполните проверку NPU в настройках.");
            } else if(gigaam) {
                npu=std::make_unique<NpuEngine>();
                npu->loadGigaam(modelPath,backend.mid(7),failure);
            } else if(backend==QStringLiteral("gpu")&&!useGpu) {
                failure=QStringLiteral("Не найден GPU для Whisper. Выберите другое устройство.");
            } else {
                ctx=whisper_init_from_file_with_params(modelPath.toUtf8().constData(),cp);
                if(!ctx)failure=QStringLiteral("не удалось загрузить модель Whisper");
            }
            if(failure.isEmpty()&&vadEnabled) { auto vp=whisper_vad_default_context_params(); vp.use_gpu=false;vp.n_threads=qMax(1,QThread::idealThreadCount());vad=whisper_vad_init_from_file_with_params(vadPath.toUtf8().constData(),vp);if(!vad)failure=QStringLiteral("Не удалось загрузить модель VAD: %1. Выберите читаемый файл Silero VAD в настройках или выключите обработку пауз.").arg(vadPath); }
            if(failure.isEmpty()) {
                std::vector<float> warm(16000,0.0f); QStringList ignored; QString err;
                if(!npu&&!decode(ctx,warm,QString(),qMax(1,QThread::idealThreadCount()),nullptr,err,ignored)) failure=QStringLiteral("прогрев Whisper: ")+err;
                if(failure.isEmpty()&&vad) {
                    auto vadParams=whisper_vad_default_params();
                    vadParams.threshold=0.5f;vadParams.min_speech_duration_ms=100;vadParams.min_silence_duration_ms=700;vadParams.speech_pad_ms=0;vadParams.samples_overlap=0;
                    auto s=whisper_vad_segments_from_samples(vad,vadParams,warm.data(),int(warm.size()));
                    if(!s) failure=QStringLiteral("прогрев VAD не выполнен"); else whisper_vad_free_segments(s);
                    whisper_vad_reset_state(vad);
                }
            }
            if(!failure.isEmpty()) { npu.reset();if(vad) whisper_vad_free(vad);vad=nullptr;if(ctx)whisper_free(ctx);ctx=nullptr;auto e=base("error",generation);e.insert("stage","load");e.insert("message",failure);e.insert("contextUsable",false);send(e);continue; }
            loaded=true; QJsonObject ready=base("ready",generation);ready.insert("modelPath",modelPath);ready.insert("vadEnabled",vadEnabled);ready.insert("vadModelPath",vadEnabled?vadPath:QString());ready.insert("backend",gigaam?backend.mid(7):backend==QStringLiteral("npu")?backend:useGpu?QStringLiteral("gpu"):QStringLiteral("cpu"));ready.insert("loadMs",timer.elapsed());send(ready); continue;
        }
        if(type=="transcribe") {
            const QString id=o.value("requestId").toString(); auto fail=[&](const QString &stage,const QString &message,bool usable){auto e=base("error",generation);e.insert("requestId",id);e.insert("stage",stage);e.insert("message",message);e.insert("contextUsable",usable);send(e);};
            const QJsonValue audio=o.value("audioPath"),basePath=o.value("outputBase"),language=o.value("language"),prompt=o.value("prompt"),threads=o.value("threads");
            const QUuid request=QUuid::fromString(id);
            if(request.isNull()||!audio.isString()||!QDir::isAbsolutePath(audio.toString())||!basePath.isString()||!QDir::isAbsolutePath(basePath.toString())||basePath.toString().endsWith(QStringLiteral(".txt"))||!language.isString()||language.toString()!=QStringLiteral("ru")||!prompt.isString()||!threads.isDouble()||threads.toInt()<1||std::floor(threads.toDouble())!=threads.toDouble()){
                fail("protocol","неверные поля transcribe",false);break;
            }
            if(!loaded||uint64_t(o.value("generation").toDouble())!=generation||haveJob) { fail("protocol","worker не готов или занят",false);continue; }
            haveJob=true; Pcm pcm=readWav(o.value("audioPath").toString()); if(!pcm.error.isEmpty()){fail("audio",pcm.error,true);haveJob=false;continue;}
            const double offset=o.value("timelineOffset").toDouble(-1);
            const bool timed=std::isfinite(offset)&&offset>=0;
            std::vector<AudioSpan> spans;
            std::vector<float> prepared; QString err;
            if(vad&& !speechPcm(vad,pcm.samples,prepared,err,timed?&spans:nullptr)){fail("vad",err,false);haveJob=false;continue;}
            if(vad&&prepared.empty()) { QSaveFile f(o.value("outputBase").toString()+QStringLiteral(".txt"));if(!f.open(QIODevice::WriteOnly)||!f.commit()){fail("write","не удалось создать пустой TXT",true);}else{auto r=base("result",generation);r.insert("requestId",id);r.insert("status","empty");r.insert("textPath",f.fileName());r.insert("reason","no_speech");send(r);} haveJob=false;continue; }
            if(!vad) {
                if(timed)spans.push_back({0,0,int64_t(pcm.samples.size())});
                prepared=std::move(pcm.samples);
            }
            // Декодер должен получить паузу даже у записи, которая кончается речью.
            constexpr size_t decoderSilenceSamples=6400; // 400 мс при 16 кГц
            prepared.resize(prepared.size()+decoderSilenceSamples,0.0f);
            QStringList lines; Progress pr{generation,id};
            QJsonArray segments;
            QJsonArray *timings=timed?&segments:nullptr;
            const bool decoded=npu?npu->decode(prepared,lines,err,timings)
                :decode(ctx,prepared,prompt.toString(),threads.toInt(1),&pr,err,lines,timings);
            if(!decoded){fail("decode",err,false);haveJob=false;continue;}
            if(timed&&!lines.isEmpty()&&!writeTimedText(basePath.toString()+QStringLiteral(".timed.txt"),segments,spans,offset,err)){
                fail("write",err,true);haveJob=false;continue;
            }
            const QString path=basePath.toString()+QStringLiteral(".txt"); QSaveFile f(path);
            if(!f.open(QIODevice::WriteOnly)){fail("write",f.errorString(),true);haveJob=false;continue;}
            QByteArray bytes=lines.join(QLatin1Char('\n')).toUtf8(); if(!bytes.isEmpty())bytes.append('\n');
            if(f.write(bytes)!=bytes.size()||!f.commit()){fail("write",f.errorString(),true);haveJob=false;continue;}
            auto r=base("result",generation);r.insert("requestId",id);r.insert("status",lines.isEmpty()?"empty":"ok");r.insert("textPath",path);r.insert("reason",lines.isEmpty()?"empty_text":"");send(r); haveJob=false; continue;
        }
        auto e=base("error",generation);e.insert("stage","protocol");e.insert("message","неизвестный тип сообщения");e.insert("contextUsable",false);send(e);break;
    }
    if (vad) whisper_vad_free(vad);
    if (ctx) whisper_free(ctx);
    return 0;
}
