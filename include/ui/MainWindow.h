#pragma once

#include "Types.h"
#include "ui/Renderer.h"
#include "engine/OllamaClient.h"
#include "ui/SettingsController.h"
#include "engine/AiAgent.h"
#include "engine/AiTools.h"
#include "engine/Harness.h"
#include "engine/TextTools.h"
#include "engine/TextAccess.h"
#include "engine/Feedback.h"
#include "utils/TextInput.h"
#include <windows.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>
#include <set>

namespace Wincast::UI {

constexpr UINT WM_WINCAST_AI_EVENT    = WM_USER + 103;
constexpr UINT WM_WINCAST_PAD         = WM_USER + 104;   // the controller: wParam = new Engine::PadEngine::UiEvent
constexpr UINT WM_WINCAST_FILES_READY = WM_USER + 105;
constexpr UINT WM_WINCAST_ICON_READY  = WM_USER + 106;
constexpr UINT WM_WINCAST_AGENT       = WM_USER + 107;
constexpr UINT WM_WINCAST_SELECTION   = WM_USER + 108;   // the selected text of the app in front is ready
constexpr UINT WM_WINCAST_WRITE_DONE  = WM_USER + 109;   // wParam: 1 pasted into the app, 0 it didn't work
constexpr UINT WM_WINCAST_ASK_FILE    = WM_USER + 110;   // run the file request stored by WM_COPYDATA
constexpr UINT WM_WINCAST_SNIP_DONE   = WM_USER + 112;   // the screen picker finished: wParam = new SnipImage or 0 (cancelled)
constexpr UINT WM_WINCAST_OCR_DONE    = WM_USER + 113;   // the text of the picked area has been read: wParam = new OcrMessage
constexpr UINT WM_WINCAST_TOOL        = WM_USER + 114;   // an AI tool step finished / needs the user's OK: wParam = new ToolMessage
constexpr UINT WM_WINCAST_TRAY        = WM_USER + 115;   // the notification icon used for timers and reminders
constexpr UINT WM_WINCAST_FEEDBACK    = WM_USER + 116;   // a feedback / crash report was sent or queued: wParam = new FeedbackResult
constexpr UINT WM_WINCAST_PLAN        = WM_USER + 118;   // the planner's plan arrived: wParam = new PlanMessage

// WM_COPYDATA id of "summarize/ask about this file" requests sent by a second Wincast launch (File Explorer menu)
constexpr ULONG_PTR kCopyDataAiFile = 0x57434641;

enum class ViewMode {
    Search,
    ActionPanel,
    AiChat,
    Settings
};

class MainWindow {
public:
    static MainWindow& Instance();

    bool Create();
    void Show();
    void Hide(bool restoreFocus = true);
    void Toggle();

    HWND GetHwnd() const { return m_hWnd; }

    // File Explorer menu: "summarize" shows a summary of the file, "ask" opens a chat with the file attached.
    void AskAboutFile(const std::wstring& path, const std::wstring& mode);

private:
    MainWindow();
    ~MainWindow();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // Input handling
    LRESULT OnKeyDown(WPARAM vk);
    bool HandleEditingKey(WPARAM vk, bool ctrl, bool shift); // returns true when consumed
    Util::TextInput& ActiveInput();
    void OnTextChanged();

    // Search view
    void UpdateResults();
    void ShowSuggestions();
    void MergeFileResults(std::vector<SearchResultItem> files);
    std::vector<ActionItem> GetActionsForCurrentItem();
    void ExecuteSelectedItem(ActionType actionType = ActionType::Open);
    void RunSystemItem(const SearchResultItem& item);
    bool SystemConfirmPending() const;
    bool IsDraggable(const SearchResultItem& item) const;
    void ExecuteActionPanelSelection();
    void EnsureSelectionVisible();
    int VisibleRowCount() const;
    int VisibleRowCount(int from) const;
    void RegroupResults();   // headings + order of the search results; keeps the selected row selected
    int RowAt(float xDip, float yDip) const;
    const std::vector<SearchResultItem>& DisplayList() const;
    std::wstring PrimaryActionLabel() const;
    std::vector<FooterPill> BuildFooterPills() const;

    // AI view
    void StartAiPrompt(const std::wstring& prompt);
    void SendAiMessage(const std::wstring& text);
    void OnAiEvent(uint64_t requestId, const Engine::AiEvent& ev);
    void FinalizeAiReply();
    void StopAiGeneration();
    void ResetAiChat();
    void UpdateAccessibility();   // tells a screen reader what the selection landed on
    void PrewarmAi();
    void CopyLatestAnswer();
    void StartChatRequest();
    void StartAgent(std::vector<Engine::Ai::Action> steps);
    void OnAgentMessage(struct AgentMessage& msg);
    void ConfirmPendingSteps();
    void DiscardPendingSteps();
    void ClearPendingChips();
    bool AiChatBusyOrUnseen() const;           // the chat must come back as it was on the next Show()
    std::wstring TakeQueuedMessages();         // the queued messages as one, emptying the queue
    Engine::Ai::AgentRunner::Callbacks MakeAgentCallbacks();

    // Native tool calling: the model calls tools, Wincast runs them (or asks first) and hands the results back
    void HandleToolCalls();
    // `invalid[i]` non-empty: calls[i] isn't run; the model reads that error instead (bad arguments, no such tool)
    void RunToolCalls(std::vector<Engine::Ai::Tools::Call> calls, bool approved, std::vector<std::wstring> invalid = {});
    void StopTask(const std::wstring& reason);  // a guard rail ended the task: say why, keep the history valid
    // Side questions (/btw): answered beside the running task, read-only, never sent with it unless added
    void StartSideQuestion(const std::wstring& question);
    void MergeSideNotes();                     // the task is over: side questions join the chat (still marked as side)
    void AddSideToChat(size_t index);          // the model sees this side question and answer from now on
    // The planner: Gemini writes a short plan, the local model carries it out
    bool WantsPlanner(const std::wstring& request) const;
    void StartPlanning(const std::wstring& request, const std::wstring& progress);
    void OnPlanMessage(struct PlanMessage& msg);
    // A long chat answered by a cloud model moves to a local one: that cloud model sums it up first
    bool WantsSummary(std::wstring& cloudProvider) const;
    void StartSummary(const std::wstring& cloudProvider, const std::wstring& request);
    void SyncApprovalQueue();                  // holds Wincast's shared approval turn while this chat waits for an OK
    void OnToolMessage(struct ToolMessage& msg);
    void CancelTools();
    void ContinueToolLoop();
    void SanitizeToolHistory();
    Engine::ChatMessage* LastVisibleAssistant();

    // Saved chats: every /ai chat is kept on disk after each answer; "/ai" lists them, Enter reopens one
    void SaveChat();
    void OpenSavedChat(const std::wstring& id);
    void DeleteSavedChat(const std::wstring& id);
    void ShowChatHistory();

    // Timers and reminders set by the AI
    void EnsureTimerTick();
    void FireDueTimers();
    void ShowSystemNotification(const std::wstring& title, const std::wstring& text);
    void RemoveTrayIcon();

    // Writing tools (select text in any app, press the shortcut, pick Rewrite / Summarize / ...)
    void BeginWritingTools();
    void OnSelectionReady(struct SelectionMessage& msg);
    void EnterWritingMenu();
    void RefreshWritingResults();
    void ExecuteWritingItem(const SearchResultItem& item);
    void StartWriting(const std::wstring& instruction, const std::wstring& title, bool summarize, bool answer = false);
    void BeginWriteJob(const std::wstring& userBubble, bool addUserBubble, const std::wstring& modelText = L"");
    void RunNextWriteStep();
    void OnWriteStepDone();
    void FinalizeWriting();
    void RefineWriting(const std::wstring& instruction);
    void RetryWriting();
    void ToggleWritingDiff();
    void ReplaceWithResult();
    bool CanReplaceTarget() const;
    std::wstring WritingStatusLine() const;

    // Read text on screen: drag a rectangle, Windows OCR reads it, then the Writing tools menu offers what to do with it
    void BeginScreenText();
    void OnSnipDone(struct SnipImage* image);
    void OnOcrDone(struct OcrMessage& result);
    void ShowNotice(const std::wstring& text);
    // Feedback and crash reports: a review of exactly what will be sent, then Enter sends it
    void BeginFeedbackReview(const SearchResultItem& item, bool diagnostics);
    void BeginCrashReview(const std::wstring& folder);
    void ReportAiAnswer();   // Ctrl+R in a chat: the latest answer, reviewed before anything is sent
    void ShowFeedbackReview();
    void SendFeedbackReview();
    void EndFeedbackReview(bool backToSearch);
    void AddCrashRows();
    // The notification-area icon: open, pause shortcuts, settings, feedback, quit
    void UpdateMainTrayIcon();
    void ShowTrayMenu();
    void SetShortcutsPaused(bool paused);
    void StartFeedbackQuery();
    void QuitWincast();
    // The game controller: overlay, Wincast features it asks for, footer hints
    void OnPadEvent(const struct PadUiEventRef& ev);
    std::vector<FooterPill> PadPills(std::vector<FooterPill> pills) const;
    // Voice typing into Wincast's own chat box: Windows' voice typing (Win+H) types through the Text Services
    // Framework, which a self-drawn text box doesn't have. While it listens, a real EDIT control (kept out of
    // sight inside the window) has the focus and takes the dictation; its text is mirrored into the chat box.
    HWND m_voiceSink = nullptr;
    WNDPROC m_voiceSinkBase = nullptr;
    bool m_voiceActive = false;
    void BeginVoiceSink();
    void EndVoiceSink(bool submit);
    static LRESULT CALLBACK VoiceSinkProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void MakeControllerLayout(HWND app);
    bool m_dwimAnswerCue = false;
    HDEVNOTIFY m_padHidNotify = nullptr;   // PlayStation / Switch Pro pads arriving (HID devices)          // hold-to-talk asked: buzz when the answer is ready   // reads the app's shortcuts and asks the AI (result: LayoutReady)
    std::vector<HWND> m_switchWindows;   // the controller's window switcher: the windows offered, in recent order
    int m_switchIndex = 0;

    // Folder jump: inside an Open / Save dialog, pick a folder that is open in File Explorer
    void BeginFolderJump();
    void RefreshJumpResults();
    void ExecuteJumpItem(const SearchResultItem& item);

    // Settings panel and global shortcuts
    void OpenSettings(bool welcome = false);   // welcome: the first-run steps instead of the tabs
    void CloseSettings();
    void ApplySettingsChange(SettingsController::Change change);
    float SettingsHeight() const;
    void RunBinding(int index);
    void ShowInternal(bool resetState);
    void TakeFocus(HWND previous);

    // Geometry, animation and painting
    void ApplyTheme();
    void PositionWindow();
    float MaxListHeight() const;
    float AiHeight() const;
    float DesiredHeight() const;
    void UpdateTargetHeight(bool animate = true);
    void SetTargetHeight(float dips, bool animate);
    void ApplyHeight(float dips);
    void AnimTick();
    void UpdateTourTimer();   // the Settings tour's stage moves: draw about 30 times a second while it does
    void StopTimersIfIdle();
    void RenderFrame();
    void Invalidate();

    HWND m_hWnd = nullptr;
    std::unique_ptr<Renderer> m_renderer;
    bool m_visible = false;
    ULONGLONG m_hiddenAt = 0;          // when the bar was last hidden (Settings > General > Start fresh)
    bool m_trackingMouse = false;

    // Search state
    ViewMode m_mode = ViewMode::Search;
    Util::TextInput m_input;
    bool m_showCursor = true;
    std::vector<SearchResultItem> m_results;
    std::vector<SearchResultItem> m_ghostResults; // keeps rows on screen while the panel collapses
    int m_selected = 0;
    int m_hover = -1;
    int m_scrollTop = 0;
    std::vector<ActionItem> m_actionItems;
    int m_actionSelected = 0;
    uint64_t m_searchGeneration = 0;

    // AI state
    Util::TextInput m_aiInput;
    std::vector<Engine::ChatMessage> m_aiMessages;
    bool m_aiGenerating = false;
    bool m_aiUnseen = false;                   // an AI answer finished while Wincast was hidden (reopening shows the chat)
    std::vector<std::wstring> m_aiQueued;      // messages typed while the AI was working: read after the current step
    std::wstring m_aiStatus;
    std::wstring m_aiModel;
    uint64_t m_aiRequestId = 0;
    float m_aiScrollY = 0.0f;
    bool m_aiStick = true;
    ULONGLONG m_lastPrewarm = 0;
    std::wstring m_chatId;                            // the saved chat this conversation is stored as (empty = not saved yet)
    uint64_t m_chatSavedFp = 0;                       // what was last saved or loaded, so an unchanged chat isn't rewritten

    // AI agent (multi-step tasks inside other apps)
    bool m_agentActive = false;                       // a task is running or waiting for the user
    bool m_awaitingConfirm = false;                   // steps are ready and wait for Enter
    bool m_feedbackReview = false;                    // the chat view shows a report preview (Enter sends, Esc goes back)
    bool m_feedbackSending = false;
    bool m_feedbackDone = false;                      // sent or queued: Enter / Esc just close
    Engine::Feedback::Report m_feedbackReport;
    std::wstring m_feedbackCrashFolder;               // set while reviewing a crash report
    std::wstring m_feedbackReturnQuery;
    bool m_mainTrayIcon = false;
    bool m_shortcutsPaused = false;
    UINT m_taskbarCreatedMsg = 0;                     // Explorer restarted: add the tray icon again
    HDEVNOTIFY m_padDevNotify = nullptr;              // controller (XUSB) arrivals
    int m_agentRound = 0;                             // how many times the model has been shown the screen
    std::vector<Engine::Ai::Action> m_pendingSteps;

    // Native tool calling
    Engine::Ai::Tools::Context m_toolCtx;             // the task's windows and whether the model read outside text
    std::shared_ptr<Engine::Code::Session> m_codeSession;   // project work of this chat (made with the first request)
    bool m_codeTask = false;                          // this request uses the project tools: longer task limits
    std::wstring m_aiWorkFolder;                     // the AI sandbox's folder for this chat (run_command / save_work_files)
    std::vector<Engine::Ai::Tools::Call> m_pendingCalls; // tool calls waiting for Enter
    std::shared_ptr<std::atomic<bool>> m_toolCancel;  // the running tool round
    std::vector<std::string> m_roundImages;           // screenshots taken in this round, sent after its results
    int m_toolRounds = 0;                             // model turns with tool calls in this request
    bool m_trayIcon = false;                          // the notification icon is currently added
    Engine::Harness::Profile m_profile;               // the model of this task: context, limits, trust
    Engine::Harness::TaskGuard m_guard;               // this task's rounds, time, cloud requests, repeats, malformed replies
    unsigned m_toolPacks = 0;                         // the tool packs this task is offered (they only grow within a task)
    unsigned m_lastPacks = 0;                         // the last task's packs: follow-ups keep them
    std::vector<Engine::ChatMessage> m_sideNotes;     // side questions and answers of the running task
    uint64_t m_sideRequestId = 0;
    bool m_sideGenerating = false;
    std::shared_ptr<Util::CancelToken> m_planToken;   // the planner request in flight
    bool m_planning = false;
    bool m_replanned = false;                         // one new plan per task at most, after steps fail
    bool m_planUsed = false;                          // this task runs a plan (failures may bring a new one)
    int m_taskFailures = 0;                           // steps of this task that failed
    // Every step of this task with what it really did (StepCheck): the final answer may only claim what these show
    std::vector<Engine::StepCheck::Step> m_ledger;
    bool m_selfChecked = false;                       // the answer was already sent back once to match the steps
    std::vector<std::wstring> m_pendingInvalid;       // beside m_pendingCalls: the error each broken call gets instead of running
    HANDLE m_approvalTurn = nullptr;                  // the shared approval mutex, owned while this chat waits for an OK

    // A file attached to the next chat message ("Ask Wincast about this file")
    std::wstring m_aiAttachName;
    std::wstring m_aiAttachText;
    std::wstring m_pendingAskPath;   // a File Explorer request waiting for the message loop
    std::wstring m_pendingAskMode;

    // Folder jump state
    std::set<std::pair<size_t, int>> m_aiExpanded;
    size_t m_aiCopied = static_cast<size_t>(-1);     // the answer just copied, and when (its button shows a check)
    ULONGLONG m_aiCopiedAt = 0;
    size_t m_aiSpeaking = static_cast<size_t>(-1);   // the answer being read aloud
    void CopyAnswer(size_t index);
    void ToggleReadAloud(size_t index);
    size_t LatestAnswerIndex() const;   // the chat's unfolded "Thinking" / step rows (message, item)
    int m_historyIndex = -1;             // which search history entry the bar shows (Up arrow)
    bool m_jumping = false;              // the list shows folders to jump an Open / Save dialog to
    HWND m_jumpDialog = nullptr;
    std::vector<std::wstring> m_jumpFolders;

    std::wstring m_note;             // a one-off message for the footer ("That command didn't run")
    int m_dragRow = -1;              // result row the mouse went down on (a click, or the start of a drag out)
    POINT m_dragStart = {};

    // System commands that ask for a second Enter (restart, shut down...)
    std::wstring m_sysConfirmId;
    ULONGLONG m_sysConfirmAt = 0;

    // Writing tools state
    struct WriteJob {
        std::wstring instruction;        // what the model must do with the text
        std::wstring title;              // shown on the user bubble ("Rewrite")
        bool summarize = false;
        std::wstring source;             // the text being worked on (the selection, later the previous result)
        bool hasSource = false;
        std::vector<std::wstring> chunks;
        size_t index = 0;
        std::wstring partials;           // summarize: the part summaries so far
        std::wstring scratch;            // output of a hidden step
        bool reducing = false;           // summarize: the final pass over the partials
        bool hiddenPhase = false;        // the running step's output is not shown
        size_t segmentStart = 0;         // where the running step's output starts in the answer
        bool running = false;
        std::wstring result;             // the latest version (what Enter pastes); answers don't change it
        std::vector<std::wstring> versions;   // every version of this session, oldest first ("undo" steps back)
        bool answer = false;             // the running request is answered in words (Explain, a question), not a version
        bool useHistory = false;         // the running request sends the whole session (a follow-up)
        std::vector<Engine::TextTools::DiffSpan> diff;
    };
    bool m_writing = false;              // the list shows the writing menu / the chat view shows a writing result
    bool m_writeCapturing = false;       // reading the selection in the background
    ULONGLONG m_writeCaptureStart = 0;   // when that started (a stuck read must not block the shortcut for good)
    std::wstring m_writeText;            // the selected text
    HWND m_writeTarget = nullptr;
    bool m_writeTerminal = false;
    bool m_writeFromOcr = false;         // the text was read from the screen: no app to paste into, "Copy text" is offered
    bool m_ocrBusy = false;              // picking an area or reading it
    std::vector<Engine::TextTools::Command> m_writeMenu;
    std::wstring m_writeSubmenu;         // id of the open submenu, empty = top level
    std::wstring m_writeNote;            // one-off footer message
    bool m_writeDiff = false;
    WriteJob m_job;

    SettingsController m_settings;

    // Geometry (DIPs unless noted)
    UINT m_dpi = 96;
    float m_scale = 1.0f;
    int m_widthPx = 750;
    int m_posX = 0;
    int m_posY = 0;
    float m_maxHeight = 540.0f;
    float m_availableHeight = 700.0f;
    float m_curHeight = 64.0f;     // height currently on screen
    float m_animFrom = 64.0f;
    float m_animTo = 64.0f;
    float m_layoutHeight = 64.0f;  // height the contents are laid out for
    double m_heightAnimStart = 0.0;
    double m_heightAnimMs = 170.0;
    bool m_heightAnimating = false;
    bool m_win11 = false;          // rounded corners, system border and the frosted backdrop are available
    int m_dotTick = 0;

    HWND m_prevWindow = nullptr;

    static constexpr UINT_PTR TIMER_CURSOR_BLINK = 1;
    static constexpr UINT_PTR TIMER_ANIM = 2;
    static constexpr UINT_PTR TIMER_FOCUS = 3;   // retries taking the focus right after opening
    static constexpr UINT_PTR TIMER_REMINDERS = 4;   // once a second while an AI timer or reminder is pending
    static constexpr UINT_PTR TIMER_TRAY_CLEANUP = 5; // removes the notification icon after a while
    static constexpr UINT_PTR TIMER_HOOK_RENEW = 6;   // every 15 minutes: hook the keyboard again (Windows may drop it)
    static constexpr UINT_PTR TIMER_PAD_DEVICES = 7;  // a device arrived: look for a controller once things settle
    static constexpr UINT_PTR TIMER_DWIM_VOICE = 8;   // hold Y: start voice typing once the chat box has the focus
    static constexpr UINT_PTR TIMER_DWIM_SUBMIT = 9;  // Y let go: send what was dictated
    static constexpr UINT_PTR TIMER_DESKTOP_WHEEL = 10;   // the keyboard & mouse wheel follows the pointer
    static constexpr UINT_PTR TIMER_TOUR = 11;            // the welcome tour's animations
    bool m_tourTimer = false;
    int m_focusRetries = 0;
    // What ApplyTheme last told Windows, so reopening doesn't repeat the compositor calls
    int m_appliedDark = -1;
    int m_appliedGlass = -1;       // what was asked for
    bool m_glassActive = false;    // what Windows accepted
    COLORREF m_appliedBorder = 0;
};

} // namespace Wincast::UI
