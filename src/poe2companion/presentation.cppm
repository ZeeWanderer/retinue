module;
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <type_traits>
#include <utility>

export module retinue.poe2.companion.presentation;
export import retinue.poe2.companion.trade;
export import retinue.poe2.companion.ledger;
export import retinue.controls;
export import retinue.pictures;

export namespace retinue::poe2::companion
{
	enum class SettingsPage
	{
		main,
		evaluate,
		market,
		session,
		offers,
		window,
		replies,
		language,
		shortcuts,
		profiles,
		warnings
	};
	enum class RecapPage
	{
		summary,
		areas,
		trades
	};
	enum class Setting
	{
		xp,
		mini,
		area_log,
		offers,
		outgoing,
		smaller,
		larger,
		league,
		recap,
		corner,
		tips,
		note_wheel,
		stash_wheel,
		command_wheel
	};
	enum class Threshold
	{
		off,
		any,
		minimum,
		maximum
	};

	enum class ReplyChange
	{
		restore,
		save,
		remove,
		cancel
	};
	enum class WindowEdit
	{
		visibility,
		compact,
		direction,
		pin,
		shorter,
		taller,
		fainter,
		stronger,
		reset,
		party,
		collapse
	};
	enum class Cue
	{
		request,
		arrival,
		listing
	};
	enum class SoundEdit
	{
		toggle,
		softer,
		louder,
		preview
	};
	struct NotificationSounds
	{
		struct Play
		{
			Cue cue;
			unsigned volume;
		};
		void enqueue(Cue);
		void cancel(Cue);
		std::optional<Play> take(Settings const&);
		bool empty() const
		{
			return !size;
		}

	private:
		// One pending slot per event kind. Bursts should not delay other cues.
		std::array<Cue, 3> pending{};
		unsigned size{};
	};

	struct WarningDraft
	{
		struct Row
		{
			std::string family, label;
			unsigned group;
			Settings::Limit limit;
			bool enabled;
			bool operator==(Row const&) const = default;
		};
		explicit WarningDraft(Settings const&);
		std::vector<Row> rows;
	};

	struct EntryOrder
	{
		unsigned index{}, count{}, offset{};
		bool movable(bool up) const
		{
			return index < count && (up ? index != 0 : index + 1 < count);
		}
	};

	struct PreferenceWrite
	{
		enum Return
		{
			settings,
			search_defaults,
			replies
		} destination;
		std::optional<unsigned> moved{};
	};

	struct PreferenceEditor
	{
		std::optional<PreferenceWrite> committing;
		std::optional<SearchOption> choosing_default;
		bool confirm_remove{};
		mutable std::map<unsigned, ui::Observable<std::string>> fields;
		RecapPage recap{};
		std::optional<service::Cursor> confirm_restart;
		ReplyGroup reply{};
		std::optional<unsigned> reply_row;
		std::optional<unsigned> listening;
		std::optional<decltype(Settings::keys)> keys;
		unsigned rule{};
		std::string family;
		unsigned warning_group{};
		std::optional<WarningDraft> warnings;
		std::optional<Profiles> profiles;
	};
	enum class EntryList
	{
		notes,
		presets,
		replies
	};
	struct PresetEdit
	{
		unsigned index{}, key{};
		bool confirm_remove{}, saving{};
		std::optional<unsigned> moved;
	};
	struct InspectEdit
	{
		unsigned row;
		std::string family;
		bool saving{};
	};
	enum class MarketPage
	{
		closed,
		saved,
		folders,
		folder_edit,
		links,
		edit
	};
	enum class OfferAction
	{
		focus,
		invite,
		whisper,
		request,
		visit,
		done,
		dismiss,
		wait,
		sold,
		thanks,
		interested,
		who,
		resend,
		ignore,
		manage,
		locate,
		folder,
		quad,
		copy_item,
		copy_type
	};
	enum class LotChange
	{
		minimum,
		less,
		more,
		maximum
	};
	enum class NoteEdit
	{
		preview,
		save,
		remove,
		kind,
		edit
	};
	enum class NotePage
	{
		edit,
		preview,
		read
	};
	struct NoteBlock
	{
		enum class Kind
		{
			text,
			heading,
			code,
			rule
		};
		Kind kind;
		std::string text;
	};
	struct NoteContent
	{
		NotePage page{};
		std::vector<NoteBlock> blocks;
		std::optional<paint::Image> image;
		std::string error;
	};
	std::string document(Note const&);
	struct NoteWrite
	{
		std::vector<Note> entries;
		std::optional<unsigned> selected;
		bool attached{true};
	};
	double overlay_scale(double width, double height, double preferred);

	struct Wheel
	{
		struct Slot
		{
			std::string title, mark;
			enum Action
			{
				add,
				list,
				read,
				copy
			} action;
			unsigned index{};
		};
		Shortcut shortcut{};
		ui::Point origin;
		std::vector<Slot> slots;
		std::optional<unsigned> selected;
		unsigned sectors() const
		{
			return slots.size() < 6 ? 6 : unsigned(slots.size());
		}
		double angle(unsigned index) const;
		ui::Point center(ui::Size canvas) const;
		bool sample(ui::Point displacement, ui::Size canvas);
	};
	enum class Confirmation
	{
		none,
		replace,
		remove,
		remove_folder
	};

	enum TextKey : unsigned
	{
		query = 1,
		save_name,
		folder_name,
		price_min,
		price_max,
		level_min,
		level_max,
		import_text,
		note_title,
		note_icon,
		command,
		command_name,
		reply_text,
		profile_name,
		profile_low,
		profile_high,
		warning_value,
		inspect_value,
		note_text = 100,
		mod_min = 1000,
		market_min = 4000,
		count_min = 5000
	};

	enum FinderButton : unsigned
	{
		stat_button = 6000,
		group_button,
		have_button,
		want_button
	};

	// The same position on a replacement page is a different action, even for the same base name.
	constexpr std::uint64_t choice_key(std::uint64_t revision, unsigned index)
	{
		return (revision << 32) | (0x10000u + index);
	}

	std::string amount(double);
	std::string amount(std::optional<double>);

	struct Artwork
	{
		ui::Fonts fonts;
		std::map<std::string, paint::Asset, std::less<>> frames;
	};
	using Assets = std::shared_ptr<Artwork const>;

	struct StashQuery
	{
		std::string name, item;
		std::optional<std::string> type;
		static StashQuery parse(std::string);
	};
	struct StashGrid
	{
		bool folder{}, quad{};
	};
	struct InboxEntry
	{
		Offer offer;
		unsigned id;
		Time received;
		std::optional<Time> arrived{};
		StashGrid grid{};
		StashQuery search{};
		bool outgoing() const
		{
			return !offer.outgoing.empty();
		}
		bool fits(unsigned cells) const
		{
			return !outgoing() && !offer.tab.empty() && offer.column && offer.row && offer.column <= cells &&
			       offer.row <= cells;
		}
		std::optional<ui::Rect> marker(double width, double height) const;
	};

	struct LibraryEditor
	{
		struct Commit
		{
			std::optional<std::string> destination;
		};
		std::optional<unsigned> entry, folder;
		std::string name, destination;
		bool assigning{};
		Confirmation confirm{};
		std::uint64_t replace_revision{};
		std::optional<Commit> committing;
	};

	struct LiveInterests
	{
		std::vector<std::string> keys;
		std::map<std::string, LiveSearch> labels;
		void remember(std::string key, LiveSearch);
	};

	struct ListingNotice
	{
		std::string key, name, color;
		unsigned count{};
		Time until;
		bool operator==(ListingNotice const&) const = default;
	};

	struct Tutorial
	{
		struct Trigger
		{
			bool eligible{};
			unsigned count{};
			std::optional<Time> last, ready;
		};
		std::array<Trigger, 5> triggers{};
		std::optional<Time> deadline, expiry, searched;
		std::optional<Tip> active;
		Completed dismissed{};
		unsigned searches{};
		bool inventory_seen{}, waystone{};

		void search(Time now)
		{
			++searches;
			searched = now;
		}
		void update(Time, poe2::state::Snapshot const*, Completed const&, bool);
	};

	enum class Pane
	{
		primary,
		market
	};

	// A window owns its requests as well as what the player sees. Changing the
	// foreground window never moves a draft or reassigns a transport revision.
	struct TradingWindow
	{
		explicit TradingWindow(std::shared_ptr<TradeBudget> const& budget) : trade_view(budget) {}
		Panel panel{};
		Trade trade_view;
		std::optional<unsigned> detail;
		ui::Observable<std::optional<unsigned>> comparison{std::nullopt};
		Time filter_at{};
		ui::Rect anchor{};
		ui::Scroll menu, rows, results;
		ui::TextInput finder_editor;
		ui::FocusState<unsigned> finder_focus;
		unsigned suggestion{};
		unsigned pending_rows{};
		bool invalid{};
		std::set<unsigned> errors;
		mutable std::map<unsigned, ui::Observable<std::string>> fields;
		bool evaluation() const
		{
			return panel == Panel::evaluate || (panel == Panel::market && !trade_view.draft.copied_item.empty());
		}
		bool item() const
		{
			return evaluation() || panel == Panel::inspect;
		}
		bool finding() const
		{
			auto kind = trade_view.picker;
			return panel == Panel::market && !evaluation() &&
			       (kind == Picker::base || kind == Picker::stat || trade_view.currency_side());
		}
		unsigned choice_count() const;
		bool eligible(unsigned) const;
		std::optional<unsigned> current_suggestion() const;
		void reveal_suggestion() const;
		void focus_market(unsigned key) const;
		void reset_finder();
		void reset_fields();
		void retire();
		void suspend() const;
	};

	struct AfkSession
	{
		bool away{};
		Panel requested{};
		std::optional<Time> until;
		void observe(bool active, std::string_view mode, Time);
		void configure(std::string_view mode, Time);
		void dismiss();
		Panel at(Time now) const
		{
			return until && now >= *until ? Panel::hidden : requested;
		}
	};

	struct Model
	{
		Workspace files;
		std::shared_ptr<TradeBudget> budget = std::make_shared<TradeBudget>();
		TradingWindow primary{budget}, market{budget};
		Pane foreground{};
		auto& pane_state(this auto& self, Pane pane)
		{
			return pane == Pane::market ? self.market : self.primary;
		}
		auto& front(this auto& self)
		{
			return self.pane_state(self.foreground);
		}
		auto const& window_order() const
		{
			return windows_;
		}
		Panel top() const
		{
			return windows_.empty() ? Panel::hidden : windows_.back();
		}
		bool trade_active() const
		{
			return top() != Panel::hidden && top() == front().panel;
		}
		auto& library_source(this auto& self)
		{
			return self.pane_state(self.library_visible() ? self.library_owner_ : self.foreground);
		}
		void activate(Panel);
		void close_window();
		std::vector<InboxEntry> offers, completed, dismissed;
		LogState log_state{};
		std::string log_title() const;
		Ledger ledger;
		std::string area_name, player_name;
		NotificationSounds sounds;
		bool sound_unavailable{};
		bool history{}, combat{}, offers_suppressed{};
		bool stash_open{};
		std::optional<service::Cursor> restart;
		bool restarting{};
		void restart_session(service::Cursor, bool confirm);
		void restart_result(bool);
		void recap_page(RecapPage);
		void swap_recap(Panel);
		void close_recap(Panel);
		void mount_recap(Panel);
		Panel mounted_recap() const;
		std::optional<unsigned> marker;
		InboxEntry const* located() const;
		void stash_action(OfferAction, InboxEntry&);
		std::span<InboxEntry const> session_trades() const;
		bool ledger_visible() const
		{
			return (settings_visible() &&
					   ((settings_page == SettingsPage::offers && history) ||
						   (settings_page == SettingsPage::session && preferences.recap == RecapPage::trades))) ||
			       (!session_trades().empty() && mounted_recap() != Panel::hidden);
		}
		bool show_offers() const;
		bool observe_inbox(poe2::state::Snapshot const*);
		void offer_tab(unsigned);
		void change_window(WindowEdit);
		void change_sound(Cue, SoundEdit);
		void clear_offers(unsigned through);
		bool needs_quad(std::string_view tab) const;
		void move_window(std::array<unsigned, 2>);
		void quote()
		{
			ledger.cycle();
		}
		void clear_history();
		void copy_party(unsigned);
		void edit_reply(ReplyGroup, unsigned);
		void save_reply(ReplyChange);
		void select_replies(ReplyGroup group)
		{
			preferences.reply = group;
		}
		std::string expand_reply(Offer const&, std::string_view) const;
		Offer const* reply_example(ReplyGroup, unsigned) const;
		void send_reply(unsigned, ReplyGroup, unsigned);
		void manage_offers();
		void reconcile_inbox(Settings const& next);
		unsigned sequence{};
		bool outgoing_tab{}, folded{};
		std::optional<unsigned> selected;
		std::optional<Tile> tile;
		LiveInterests interests;
		bool alerts_enabled() const
		{
			return files.settings.alerts == "silent" || files.settings.alerts == "sound";
		}
		// nullopt is the whole library; the empty name is Unfiled.
		std::optional<std::string> folder;
		LibraryEditor editor;
		std::optional<Library> pending_library;
		std::optional<Settings> pending_settings;
		WindowPositions moved;
		PreferenceEditor preferences;
		std::optional<InspectEdit> inspection;
		std::map<unsigned, session::Chord> conflicts;
		bool accepts_shortcut(Shortcut key) const;
		void clipboard_failed(Time);
		Tutorial tutorial;
		Completed seen{};
		void dismiss_tip(Tip);
		void save_tips();
		bool has_filters() const;
		unsigned active{}, confirm{};
		std::uint64_t generation{1};
		MarketPage market_page{};
		ui::Scroll library_scroll;
		SettingsPage settings_page{};
		ui::Scroll settings_scroll;
		bool settings_visible() const;
		bool item_menu() const
		{
			return front().item() && front().trade_view.picker != Picker::none;
		}
		AfkSession afk;
		ui::Scroll report_scroll;
		std::optional<unsigned> area_key;
		bool copying{}, saving{};
		unsigned copy_request{};
		NoteContent content;
		ui::FocusState<unsigned> utility_focus;
		std::optional<PresetEdit> preset;
		bool reload_notes{};
		std::optional<NoteWrite> pending_notes;
		std::optional<Wheel> wheel;
		struct Feedback
		{
			std::string message;
			Time until;
		};
		std::optional<Feedback> feedback;
		std::optional<Note> editing;
		bool library_visible() const
		{
			return market_page != MarketPage::closed;
		}
		std::optional<Document> save;
		std::string status;
		mutable std::string copy, browse;
		ui::Scroll inbox_scroll;
		auto& editors(unsigned key) const
		{
			if (key == save_name || key == folder_name || key == import_text) return library_fields_;
			if (key == inspect_value || key == note_title || key == note_icon || key == note_text || key == command ||
				key == command_name)
				return primary.fields;
			return key >= reply_text && key <= warning_value ? preferences.fields : front().fields;
		}

		explicit Model(Workspace data) : files(std::move(data)) {}
		void suspend() const;
		void open(Panel);
		void clear();
		void shortcut(Shortcut);
		void cancel_copy();
		void copied(std::string, Time now = Clock::now(), std::string error = {});
		void item_response(Time);
		void present(Changes, Time now = Clock::now());
		void bindings(std::vector<session::WindowBinding>&) const;
		void settings_screen(SettingsPage);
		void trade_settings();
		void pick_default(SearchOption);
		void choose_default(SearchOption, std::string);
		void dismiss_layer();
		void clear_modifiers();
		void toggle_fold()
		{
			folded = !folded;
			marker.reset();
		}
		void respond(OfferAction, unsigned);
		void stop_alerts()
		{
			sounds.cancel(Cue::listing);
			interests = {};
		}

		void search();
		void refresh();
		void sort_by(std::string);
		void pick(Picker);
		void choose(unsigned);
		void choose_row(std::uint64_t revision, unsigned);
		void next_choices();
		void back();
		void use_profile(ProfileId);
		void reveal_modifiers(ModDisplay mode)
		{
			front().trade_view.mod_display = mode;
		}
		void toggle_estimate();
		void apply_suggestions();
		void toggle_rarity();
		void toggle_level();
		void toggle_base();
		void choose_variant(unsigned);
		void toggle_condition(unsigned);
		void select_modifier(unsigned);
		void open_wiki();
		void open_results();
		void watch_results();
		void show_listing(unsigned);
		void copy_whisper(unsigned);
		void copy_price(unsigned, unsigned);
		void fold_seller(unsigned);
		void adjust_lots(unsigned, unsigned, LotChange);
		void add_listing_stats(unsigned);

		void group_by_seller();
		void new_search();
		void toggle_exchange();
		void swap_currencies();
		void clear_side();
		void add_group();
		void pick_stat_option(unsigned);
		void select_group(unsigned);
		void remove_group();
		void remove_stat(unsigned);
		void toggle_stat(unsigned);

		void saved_searches();
		void share_links();
		void edit_search(unsigned);
		void save_search();
		void commit_search();
		bool replacing_search() const
		{
			return editor.confirm == Confirmation::replace &&
			       editor.replace_revision == library_source().trade_view.draft_revision;
		}
		void replace_search();
		void delete_search();
		void load_search(unsigned, SearchMode);
		void show_folders();
		void choose_folder(unsigned);
		void unfiled();
		void edit_folder(unsigned);
		void save_folder();
		void delete_folder();
		void share_folder();
		void share_search(unsigned);
		void import_search();
		void accept_search();
		void finish_library(bool saved);
		void cycle_alerts();
		void edit_note(unsigned);
		void read_note(unsigned);
		void close_note();
		void back_note();
		void set_page(NotePage);
		bool wheel_enabled(Shortcut) const;
		void begin_wheel(Shortcut, ui::Point);
		bool steer(ui::Point displacement, ui::Size canvas, bool down);
		void cancel_wheel();
		void update_note(NoteEdit);
		void copy_preset(unsigned);
		void toggle_setting(Setting);
		void listen(unsigned);
		void capture(session::Chord);
		void restore_keys();
		void save_keys();
		void edit_preset(unsigned);
		void bind_preset(unsigned key)
		{
			if (!preset || preset->saving) return;
			preset->confirm_remove = false;
			preset->key = key;
		}
		EntryOrder entry_order(EntryList) const;
		void move_entry(EntryList, bool up);
		void save_preset(bool remove);
		void cancel_preset();
		void select_profile(unsigned);
		void add_profile();
		void remove_profile();
		void move_profile(bool up);
		void include_category(unsigned);
		void default_for(unsigned);
		void include_section(unsigned);
		void copy_active();
		void reveal_merged();
		void save_profiles();
		void warning_group(unsigned);
		void edit_warning(std::string);
		void inspect_warning(unsigned);
		void set_warning(Threshold);
		void toggle_warning(unsigned);
		void suggested_warnings();
		void clear_warnings();
		void save_warnings();
		void finish_preferences(bool saved);
		void set_language(unsigned);
		void show_market();
		void dismiss_library();

		bool edited(unsigned, Time);
		void reset_fields();
		void transfer_ready(TradingWindow&);
		void direction(bool outgoing);
		std::string text(unsigned key) const;

	private:
		// Stacking order is independent of the trade pane that owns a request or draft.
		std::vector<Panel> windows_;
		Pane library_owner_{};
		mutable std::map<unsigned, ui::Observable<std::string>> library_fields_;
		void raise(Panel);
		void retire(Pane);
		void item_missed(std::string, Time);
		void cancel_inspection();
		void reset_preference_fields();
		void toggle_settings();
		void show(Panel);
		void begin_market(bool exchange);
		void revise_group(std::optional<unsigned>, bool remove);
		void open_trade_site(std::string_view, std::optional<LiveSearch> = {});
		bool can_edit(Confirmation request = Confirmation::none);
		void select_folder(std::optional<std::string>);
		bool store_settings(Settings);
		void commit_preferences(Settings, PreferenceWrite);
		bool read_profile();
		void write(Document);
		void reply(Shortcut);
		void library_page(MarketPage);
		void back_to_library();
		void store_library(Library, std::optional<std::string> destination);
		void save_item(bool replace);
		void accept_import();
	};

	struct Hud
	{
		using Rows = std::vector<std::pair<std::string, std::string>>;
		struct Mini
		{
			RecapPage page{};
			Rows rows;
			bool operator==(Mini const&) const = default;
		};
		struct Report
		{
			Panel panel{};
			unsigned closing{};
			bool trade_page{};
			Rows summary, areas;
			bool operator==(Report const&) const = default;
		};
		bool corner{};
		std::string line;
		std::string experience;
		std::optional<Mini> mini{};
		std::optional<Report> report{};
		std::string area_context{};
		bool visible() const
		{
			return corner || !line.empty() || !experience.empty() || report || mini;
		}
		bool operator==(Hud const&) const = default;
	};

	class HudProjection
	{
		RecapPage page_{};
		Panel rotating_{};
		std::optional<Time> turn_, deadline_;
		void wake(Time);
		void rotate(Panel, Time, bool areas, bool trades);

	public:
		std::optional<Time> deadline() const
		{
			return deadline_;
		}
		Hud project(Model const&, poe2::state::Snapshot const*, service::ExileSession const*, Time,
			std::uint64_t wall_ms, std::string diagnostic = {});
	};

	struct Recap
	{
		service::Cursor cursor{};
		std::optional<service::ExileProgress> progress;
		std::uint64_t observed_ms{};
	};

	class CurrencyArt
	{
		struct Entry
		{
			session::PictureSlot slot{nullptr};
			ui::Observable<std::string> label{std::string{}};
			session::Read read;
			std::optional<service::ImageObject> file;
			std::string path;
			bool requested{};
		};
		std::map<std::string, Entry> entries_;
		std::unique_ptr<session::Pictures> pictures_;
		session::Read catalog_;
		std::uint64_t publication_{};
		std::string quote_;
		std::size_t count_{};

	public:
		session::Picture image(std::string const& id) const;
		std::string label(std::string const& id) const;
		void advance(compute::Executor&, Trade const&, Time);
		void watch(session::Poll&, std::optional<Time>&) const;
	};

	class Panels final : public session::Controller
	{
		struct StashRead
		{
			session::Read channel;
			std::uint64_t revision{};
			std::vector<unsigned> requested;
			bool advance(Model&, Time, bool visible);
		} stash_;
		service::Cursor notice_cursor_{};
		HudProjection projection_;
		std::optional<Time> last_sound_;
		TradePort transport_, market_transport_;
		std::map<Panel, ui::PanelPosition> positions_;
		LedgerPort valuation_;
		session::Operation<Workspace> saving_;
		session::Operation<Notebook> notebook_;
		bool load_notes(Model&, compute::Executor&);
		session::Operation<paint::Image> image_;
		std::uint64_t image_owner_{};
		bool load_picture(Model&, compute::Executor&);

	public:
		ui::Observable<Model> model;
		ui::PanelPosition const& position(Panel);
		ui::DragGesture drag(Panel);
		static constexpr unsigned finder_rows = 6;
		ui::GestureState<ui::Point> moving_offer{{}};
		ui::HoverState<unsigned> whisper;
		ui::Observable<Hud> banner{{}};
		ui::Observable<Recap> recap{{}};
		ui::Observable<Quota> quota{{}};
		CurrencyArt currencies, market_currencies;
		ui::Observable<std::vector<ListingNotice>> notices{{}};
		explicit Panels(Workspace data) : model(Model(std::move(data))) {}
		Panels(Panels const&) = delete;
		ui::Binding<std::string> field(unsigned key, std::string initial = {}, std::optional<Pane> pane = {});
		// Do not apply an old frame's controls to a newly opened item.
		template <class... Args>
		auto action(void (Model::*operation)(Args...), std::type_identity_t<Args>... args)
		{
			return actionIn(std::nullopt, operation, std::move(args)...);
		}
		template <class... Args>
		auto actionIn(std::optional<Pane> pane, void (Model::*operation)(Args...), std::type_identity_t<Args>... args)
		{
			return [request = requestIn(pane, operation), args...]
			{
				request(args...);
			};
		}
		template <class... Args>
		auto requestIn(std::optional<Pane> pane, void (Model::*operation)(Args...))
		{
			return [this, stamp = model.project<&Model::generation>()(), pane, operation](Args const&... args)
			{
				model.update(
					[&](Model& current)
					{
						if (current.generation != stamp || (pane && *pane != current.foreground)) return false;
						current.status.clear();
						(current.*operation)(args...);
						return true;
					});
			};
		}
		void shortcut(Shortcut);
		void suspend();
		void clear();
		void watch(session::Poll&, std::optional<Time>&, Time) const;
		void advance(compute::Executor&, Time, poe2::state::Snapshot const* = nullptr, bool visible = true);
		void follow(Client&, compute::Executor&, Time);
		void hud(Client&, Time, bool visible);
		bool alert(service::LiveSearches const&, Time);
		bool capture_keyboard() const override
		{
			return model->preferences.listening.has_value();
		}
		bool window_shortcut(session::Key const&) override;
		bool editor_key(ui::TextInput const&, session::Key const&) override;
		void receive(session::Event const&, ui::Interaction const&, bool) override;
	};
} // namespace retinue::poe2::companion
