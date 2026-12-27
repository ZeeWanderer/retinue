module;
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
#include <re2/re2.h>

module retinue.poe2.companion.journal;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;
	namespace
	{
		using View = std::string_view;
		constexpr struct
		{
			View join, leave;
		} visits[]{
			{" has joined the area.", " has left the area."},
			{" a rejoint la zone.", " a quitté la zone."},
			{" hat das Gebiet betreten.", " hat das Gebiet verlassen."},
			{" entrou na área.", " saiu da área."},
			{" se ha unido al área.", " ha abandonado el área."},
			{" присоединился.", " покинул область."},
			{" bölgeye katıldı.", " bölgeden ayrıldı."},
			{" เข้าสู่ด่าน", " ออกจากด่าน"},
			{" 進入了此區域。", " 離開了此區域。"},
			{" 进入了此区域。", " 离开了此区域。"},
			{" 님이 지역에 들어왔습니다.", " 님이 지역에서 나갔습니다."},
			{"がエリアに参加しました。", "がエリアから退場しました。"},
		};
		constexpr struct
		{
			View on, end, off;
		} afk[]{
			{"AFK mode is now ON. Autoreply \"", "\"", "AFK mode is now OFF."},
			{"AFK modu artık AÇIK. Otomatik yanıt: \"", "\"", "AFK modu artık KAPALI."},
			{"暫離模式啟動。自動回覆 「", "」", "暫離模式關閉。"},
			{"เปิดโหมด AFK แล้ว ตอบกลับอัตโนมัติ \"", "\"", "ปิดโหมด AFK แล้ว"},
			{"El modo Ausente está habilitado. Autorespuesta \"", "\"", "El modo Ausente está deshabilitado."},
			{"暂离模式启动。将自动回复 \"", "\"", "暂离模式关闭。"},
			{"Режим \"отошёл\" включён. Авто-ответ \"", "\".", "Режим \"отошёл\" выключен."},
			{"Modo LDT ativado. Resposta automática: \"", "\"", "Modo LDT desativado."},
			{"자리 비움 모드를 설정했습니다. \"", "\"을(를) 자동으로 답신합니다.", "자리 비움 모드를 해제했습니다."},
			{"AFKモードがONになっています。自動応答 \"", "\"", "AFKモードはOFFになっています。"},
			{"AFK-Modus ist nun AN. Automatische Antwort: '", "'", "AFK-Modus ist nun AUS."},
			{"Le mode Absent (AFK) est désormais activé. Réponse automatique : «", "»",
				"Le mode Absent (AFK) est désactivé."},
		};

		// The sender's site language need not match the game language.
		constexpr View patterns[]{
			"Hi, I'd like to buy your {want} for my {have} in {league}",
			"Salut, je voudrais t'acheter {want} contre {have} (ligue {league})",
			"Hi, ich möchte dein {want} für mein {have} in der {league}-Liga kaufen",
			"Olá, eu gostaria de comprar seu {want} por meu(s) {have} na {league}",
			"Здравствуйте, хочу купить у вас {want} за {have} в лиге {league}",
			"สวัสดี เราต้องการแลก {have} ของเรากับ {want} ของคุณในลีก {league}",
			"Hola, quiero comprar tu(s) {want} por mi(s) {have} en la liga {league}",
			"안녕하세요, {league} 리그의 {want}(을)를 {have}(으)로 구매하고 싶습니다",
			"こんにちは、私は{league}であなたの{want}を私の{have}で購入したいです。",
			"嗨，我想在{league}用{have}購買你的{want}",
			"Hi, I would like to buy your {item} listed for {have} in {league}",
			"Bonjour, je souhaiterais t'acheter {item} pour {have} dans la ligue {league}",
			"Hi, ich möchte '{item}' zum angebotenen Preis von {have} in der {league}-Liga kaufen",
			"Olá, eu gostaria de comprar seu {item} listado por {have} na {league}",
			"Здравствуйте, хочу купить у вас {item} за {have} в лиге {league}",
			"สวัสดี เราต้องการซื้อ {item} ที่คุณตั้งขายไว้ในราคา {have} ในลีก {league}",
			"Hola, quisiera comprar tu {item} listado por {have} en {league}",
			"안녕하세요, {have}(으)로 올려놓은 {league} 리그의 {item}(을)를 구매하고 싶습니다",
			"こんにちは、{league} リーグで {have} で売っている、あなたの {item} を購入したいです",
			"你好，我想購買 {item} 標價 {have} 在 {league}",
			"你好，我希望购买你的{item} ，标价 {have} ，在 {league}区",
			"Hi, I would like to buy your {item} in {league}",
			"Bonjour, je souhaiterais t'acheter {item} dans la ligue {league}",
			"Hi, ich möchte '{item}' in der {league}-Liga kaufen",
			"Olá, eu gostaria de comprar seu {item} na {league}",
			"Здравствуйте, хочу купить у вас {item} в лиге {league}",
			"สวัสดี เราต้องการซื้อ {item} ในลีก {league}",
			"Hola, quisiera comprar tu {item} en {league}",
			"안녕하세요, {league} 리그의 {item}(을)를 구매하고 싶습니다",
			"こんにちは、{league} リーグであなたの {item} を購入したいです",
			"你好，我想購買 {item} 在 {league}",
			"您好，我想在{league}中购买您的{item}",
		};
		struct Template
		{
			std::array<View, 3> keys{};
			unsigned count{};
			std::unique_ptr<RE2> expression;

			explicit Template(View message)
			{
				std::string code;
				while (!message.empty())
				{
					auto start = message.find('{');
					code += RE2::QuoteMeta(message.substr(0, start));
					if (start == message.npos) break;
					auto end = message.find('}', start + 1);
					auto key = message.substr(start + 1, end - start - 1);
					keys[count++] = key;
					code += key == "league" ? R"(([^()（）]+))" :
					        key == "item"   ? "(.+)" :
					                          R"(([0-9]+(?:[.,][0-9]+)? .+))";
					message.remove_prefix(end + 1);
				}
				expression = std::make_unique<RE2>(code);
			}
			bool match(View text, Offer& out) const
			{
				std::array<View, 4> fields{};
				if (!expression->Match(text, 0, text.size(), RE2::ANCHOR_BOTH, fields.data(), count + 1)) return false;
				for (unsigned i = 0; i < count; ++i)
				{
					auto token = fields[i + 1];
					if (token.find_first_not_of(' ') == token.npos) return false;
					if (keys[i] == "league") out.league = token;
					else if (keys[i] == "have") out.price = token;
					else out.item = token;
				}
				return true;
			}
		};

		bool player_name(View value)
		{
			// RE2 expands a bounded repeat of Unicode categories into a large program.
			// FullMatch validates UTF-8, so non-continuation bytes count code points.
			static const RE2 name(R"([\p{L}\p{N}_]+)");
			return value.size() <= 48 * 4 && RE2::FullMatch(value, name) &&
			       std::ranges::count_if(value, [](unsigned char c) { return (c & 0xc0) != 0x80; }) <= 48;
		}

		std::optional<Entry> decode(std::string message, Monitor enabled)
		{
			static const RE2 markup("<<[^>]+>>");
			RE2::GlobalReplace(&message, markup, "");
			View line = message;
			if (line.starts_with(": "))
			{
				line.remove_prefix(2);
				if (enabled.away)
					for (auto& m : afk)
					{
						if (line == m.off) return false;
						if (line.starts_with(m.on) && line.substr(m.on.size()).ends_with(m.end)) return true;
					}
				if (enabled.trade)
					for (auto& m : visits)
					{
						bool here = line.ends_with(m.join);
						if (!here && !line.ends_with(m.leave)) continue;
						auto player = line.substr(0, line.size() - (here ? m.join : m.leave).size());
						if (player_name(player)) return Presence{std::string(player), here};
					}
				return {};
			}
			if (!enabled.trade || !line.starts_with('@')) return {};
			static const RE2 whisper(
				R"msg((?i)^@(?:(from|de|von|差出人|수신|от кого|จาก|來自|来自)|to|à|an|宛先|발신|para|кому|ถึง|向) (?:<[^>]*> )*([^:]+): *(.+)$)msg");
			static const RE2 position(
				R"msg((.+?)(?: \(|，（)(?:stash tab|onglet de réserve|Truhenfach|aba do baú:|секция|แท็บ|pestaña de alijo|보관함 탭|スタッシュタブ|倉庫頁|市集页|仓库标签：) ?"(.*)"[^0-9]+([0-9]+)[^0-9]+([0-9]+)[^0-9)）]*[)）])msg");
			Offer offer;
			View incoming, body, base;
			if (!RE2::FullMatch(line, whisper, &incoming, &offer.player, &body) || !player_name(offer.player) ||
				body.size() > 1536 || std::ranges::any_of(body, [](unsigned char c) { return c < 32 || c == 127; }))
				return {};
			if (incoming.empty()) offer.outgoing = body;
			if (RE2::FullMatch(body, position, &base, &offer.tab, &offer.column, &offer.row))
			{
				if (!offer.column || !offer.row) return {};
				body = base;
			}
			static const auto requests = []
			{
				std::vector<Template> list;
				for (auto pattern : patterns) list.emplace_back(pattern);
				return list;
			}();
			for (auto& request : requests)
				if (request.match(body, offer)) return offer;
			return {};
		}
	} // namespace

	std::optional<Entry> Journal::parse(View line, Monitor monitor)
	{
		if (line.empty() || line.size() > 4096) return {};
		if (line.back() == '\r') line.remove_suffix(1);
		auto end = line.find("] ");
		if (end == line.npos) return {};
		auto prefix = line.substr(0, end);
		auto body = line.substr(end + 2);
		unsigned client{};
		if (monitor.area && (body.starts_with("Generating level ") || body.starts_with("Tile hash: ")))
		{
			static const RE2 header(R"([0-9a-fA-F /:.-]* ([0-9]+) [a-fA-F0-9]+ \[(INFO|DEBUG) Client ([0-9]+))");
			static const RE2 generation(
				R"area(Generating level ([0-9]+) area "([A-Za-z0-9_]{1,128})" with seed ([0-9]+))area");
			static const RE2 hash(R"(Tile hash: ([0-9]+))");
			std::uint64_t tick{};
			View kind;
			if (!RE2::FullMatch(prefix, header, &tick, &kind, &client)) return {};
			if (body.starts_with("Generating level ") && kind == "DEBUG")
			{
				pending_.reset();
				unsigned seed{};
				Tile area;
				if (RE2::FullMatch(body, generation, &area.level, &area.area, &seed) && area.level && area.level <= 100)
					pending_ = Generated{tick, client, std::move(area)};
				return Tile{};
			}
			if (!body.starts_with("Tile hash: ") || kind != "INFO") return {};
			auto known = std::exchange(pending_, {});
			if (!known || known->client != client || tick < known->tick || tick - known->tick > 30000 ||
				!RE2::FullMatch(body, hash, &known->area.hash) || !known->area.hash)
				return Tile{};
			return std::move(known->area);
		}
		static const RE2 header(R"([0-9a-fA-F /:.-]*\[INFO Client ([0-9]+))");
		if ((!monitor.trade && !monitor.away) || body.empty() ||
			(body.front() != ':' && body.front() != '@' && body.front() != '<') ||
			!RE2::FullMatch(prefix, header, &client))
			return {};
		return decode(std::string(body), monitor);
	}

	Status Log::read(compute::Executor& pool)
	{
		struct Chunk
		{
			std::string bytes;
			Cursor cursor;
			bool gap{}, missing{}, more{};
		};
		compute::Graph graph;
		auto bytes = graph.blocking(
			[path = directory_, prior = cursor_, want = monitor_](std::stop_token stop) -> Result<Chunk>
			{
				Chunk chunk;
				if (stop.stop_requested()) return fail(Errc::cancelled, "read game log");
				session::Fd dir(::open(path.c_str(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY));
				constexpr int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
				session::Fd file;
				if (dir.get() >= 0)
				{
					file = session::Fd(::openat(dir.get(), "Client.txt", flags));
					if (file.get() < 0 && errno == ENOENT)
						file = session::Fd(::openat(dir.get(), "KakaoClient.txt", flags));
				}
				if (file.get() < 0)
				{
					if (errno != ENOENT) return fail(Errc::io, "cannot open game log", errno);
					chunk.gap = prior.inode != 0;
					chunk.missing = true;
					return chunk;
				}
				struct stat st{};
				if (::fstat(file.get(), &st)) return fail(Errc::io, "cannot inspect game log", errno);
				if (!S_ISREG(st.st_mode) || st.st_size < 0) return fail(Errc::io, "game log is not a regular file");
				auto end = std::uint64_t(st.st_size);
				auto& cursor = chunk.cursor;
				bool attach = prior.device != st.st_dev || prior.inode != st.st_ino || prior.offset > end ||
				              end - prior.offset > 512 * 1024;
				if (attach)
				{
					chunk.gap = prior.inode != 0;
					cursor.device = st.st_dev;
					cursor.inode = st.st_ino;
					cursor.offset = end;
				}
				else
				{
					cursor = prior;
					// Validate the full prior extent before rereading a split line.
					cursor.offset -= cursor.reread;
					cursor.reread = 0;
				}

				// Only area discovery can rewind. Gate live consumers by the start
				// of each line, including partial lines and reads spanning batches.
				bool history = want.area && !cursor.area;
				if (history || attach)
				{
					auto unread = cursor.offset - cursor.partial.size();
					auto start = end - std::min<std::uint64_t>(end, history ? 256 * 1024 : 1);
					cursor.offset = std::min(start, unread);
					cursor.skip = cursor.offset != 0 && (cursor.offset < unread || cursor.skip);
					cursor.partial.clear();
					if (cursor.trade_from) cursor.trade_from = std::max(*cursor.trade_from, unread);
					if (cursor.away_from) cursor.away_from = std::max(*cursor.away_from, unread);
				}
				if (want.trade && !cursor.trade_from) cursor.trade_from = end;
				if (want.away && !cursor.away_from) cursor.away_from = end;
				cursor.area = want.area;
				auto size = std::min<std::uint64_t>(end - cursor.offset, history ? 256 * 1024 : 32768);
				chunk.bytes.resize(size);
				if (size && ::pread(file.get(), chunk.bytes.data(), size, cursor.offset) != ssize_t(size))
					return fail(Errc::io, "read game log", errno);
				cursor.offset += size;
				chunk.more = cursor.offset < end;
				return chunk;
			});
		auto parsed = graph.produce(
			[want = monitor_](compute::Team&, Chunk const& chunk)
			{
				Batch out{chunk.cursor, {chunk.gap, chunk.missing, {}}, chunk.more};
				auto& c = out.cursor;
				auto offset = c.offset - chunk.bytes.size();
				auto line = offset - c.partial.size();
				for (auto ch : chunk.bytes)
				{
					++offset;
					if (ch == '\n')
					{
						if (!c.skip)
						{
							Monitor mode{
								c.trade_from && line >= *c.trade_from, c.away_from && line >= *c.away_from, want.area};
							if (auto item = c.journal.parse(c.partial, mode))
								out.changes.entries.push_back(std::move(*item));
						}
						c.partial.clear();
						c.skip = false;
						line = offset;
					}
					else if (!c.skip)
					{
						if (c.partial.size() == 4096) c.skip = true;
						else c.partial += ch;
					}
				}
				return out;
			},
			bytes);
		return work_.start(pool, std::move(graph), parsed);
	}

	void Log::reset()
	{
		cursor_ = {};
		work_.reset();
		monitor_ = {};
		due_ = {};
	}

	void Log::bind(std::optional<session::Loaded> const& game)
	{
		reset();
		directory_.clear();
		if (game && !game->path.empty()) directory_ = std::filesystem::path(game->path).parent_path() / "logs";
	}

	std::optional<LogPosition> Log::position() const
	{
		if (!cursor_.inode) return {};
		LogPosition saved = cursor_;
		// A skipped oversized record has no prefix worth reconstructing.
		if (!saved.skip) saved.reread += cursor_.partial.size();
		return saved;
	}

	void Log::resume(LogPosition const& saved)
	{
		reset();
		static_cast<LogPosition&>(cursor_) = saved;
	}

	Result<std::optional<Changes>> Log::advance(compute::Executor& pool, Time now, Monitor want)
	{
		if (directory_.empty() || want == Monitor{})
		{
			if (monitor_ != Monitor{} || cursor_.inode) reset();
			return {};
		}
		if (want != monitor_)
		{
			// Work owns a copy; retry uncommitted input from the accepted cursor.
			work_.reset();
			if (!want.trade) cursor_.trade_from.reset();
			if (!want.away) cursor_.away_from.reset();
			if (!want.area)
			{
				cursor_.area = false;
				cursor_.journal = {};
			}
			due_ = {};
			monitor_ = want;
		}
		if (auto batch = work_.take())
		{
			due_ = now + 1s;
			if (!*batch)
			{
				cursor_ = {};
				return std::unexpected(batch->error());
			}
			auto& out = **batch;
			cursor_ = std::move(out.cursor);
			if (!out.changes.missing) due_ = now + (out.more ? 0ms : 250ms);
			return std::move(out.changes);
		}
		if (!work_.busy() && now >= due_)
			if (auto ok = read(pool); !ok)
			{
				due_ = now + 1s;
				return std::unexpected(ok.error());
			}
		return {};
	}

	void Log::watch(session::Poll& poll, std::optional<Time>& until) const
	{
		if (work_.busy()) work_.watch(poll);
		else if (monitor_ != Monitor{} && (!until || *until > due_)) until = due_;
	}
} // namespace retinue::poe2::companion
