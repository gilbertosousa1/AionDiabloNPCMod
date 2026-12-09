#include "aion/aion_chat.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <thread>
#include <vector>
#include <cstdio>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#endif

#include "DiabloUI/ui_flags.hpp"
#include "control/control_text_prompt.hpp"
#include "engine/random.hpp"
#include "inv.h"
#include "items.h"
#include "player.h"
#include "plrmsg.h"
#include "towners.h"
#include "utils/algorithm/container.hpp"
#include "utils/file_util.h"
#include "utils/paths.h"
#include "utils/str_cat.hpp"
#include "utils/utf8.hpp"

namespace devilution {
namespace aion {
namespace {

struct ChatMessage {
	std::string role; // "player" or "npc"
	std::string text;
	std::string actionType;
	std::string actionDetail;
};

struct PendingResult {
	std::string npc;
	std::string playerText;
	std::string speech;
	std::string actionType;
	std::string actionDetail;
	std::string targetNpc;
	bool ok = false;
	std::string error;
};

std::mutex g_mutex;
std::vector<ChatMessage> g_history;
std::optional<PendingResult> g_pending;
std::atomic<bool> g_busy { false };
std::string g_activeNpc = "Deckard Cain";
_talker_id g_activeNpcId = TOWN_STORY;
std::string g_status;
/** Last NPC response shown in FreeChat until the player presses Enter. */
std::string g_pendingReply;

std::string ToLowerAscii(std::string s)
{
	for (char &c : s)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

std::string NpcNameForId(_talker_id id)
{
	switch (id) {
	case TOWN_SMITH: return "Griswold";
	case TOWN_HEALER: return "Pepin";
	case TOWN_TAVERN: return "Ogden";
	case TOWN_STORY: return "Deckard Cain";
	case TOWN_DRUNK: return "Farnham";
	case TOWN_WITCH: return "Adria";
	case TOWN_BMAID: return "Gillian";
	case TOWN_PEGBOY: return "Wirt";
	case TOWN_FARMER: return "Lester";
	case TOWN_GIRL: return "Celia";
	case TOWN_COWFARM: return "Complete Nut";
	default: return "Deckard Cain";
	}
}

std::string SafeNpcFile(std::string npc)
{
	std::string out;
	out.reserve(npc.size());
	for (unsigned char c : npc) {
		if (std::isalnum(c) || c == '_' || c == '-') out.push_back(static_cast<char>(std::tolower(c)));
		else if (c == ' ' || c == '.') out.push_back('_');
	}
	if (out.empty()) out = "npc";
	return out;
}

std::string MemoryPath(const std::string &npc)
{
	std::string dir = paths::PrefPath() + "aion_chat" + static_cast<char>(std::filesystem::path::preferred_separator);
	std::filesystem::create_directories(dir);
	return dir + "memory_" + SafeNpcFile(npc) + ".jsonl";
}

std::string JsonEscape(const std::string &s)
{
	std::string out;
	out.reserve(s.size() + 16);
	for (unsigned char c : s) {
		switch (c) {
		case '\\': out += "\\\\"; break;
		case '"': out += "\\\""; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if (c < 0x20) {
				char buf[8];
				snprintf(buf, sizeof(buf), "\\u%04x", c);
				out += buf;
			} else {
				out.push_back(static_cast<char>(c));
			}
		}
	}
	return out;
}

std::string ExtractJsonString(const std::string &json, const std::string &key)
{
	const std::string needle = "\"" + key + "\"";
	size_t pos = json.find(needle);
	if (pos == std::string::npos) return {};
	pos = json.find(':', pos + needle.size());
	if (pos == std::string::npos) return {};
	pos++;
	while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) pos++;
	if (pos >= json.size() || json[pos] != '"') return {};
	pos++;
	std::string out;
	while (pos < json.size()) {
		char c = json[pos++];
		if (c == '"') break;
		if (c == '\\' && pos < json.size()) {
			char e = json[pos++];
			switch (e) {
			case '"': out.push_back('"'); break;
			case '\\': out.push_back('\\'); break;
			case 'n': out.push_back('\n'); break;
			case 'r': out.push_back('\r'); break;
			case 't': out.push_back('\t'); break;
			default: out.push_back(e); break;
			}
		} else {
			out.push_back(c);
		}
	}
	return out;
}

std::string ExtractNestedActionField(const std::string &json, const std::string &key)
{
	size_t actionPos = json.find("\"action\"");
	if (actionPos == std::string::npos) return {};
	size_t brace = json.find('{', actionPos);
	if (brace == std::string::npos) return {};
	// naive: find matching brace
	int depth = 0;
	size_t end = brace;
	for (; end < json.size(); end++) {
		if (json[end] == '{') depth++;
		else if (json[end] == '}') { depth--; if (depth == 0) { end++; break; } }
	}
	return ExtractJsonString(json.substr(brace, end - brace), key);
}

std::string DetectLanguage(const std::string &text)
{
	const std::string low = ToLowerAscii(text);
	auto has = [&](const char *w) { return low.find(w) != std::string::npos; };
	for (auto *w : {"portugu", "pt-br"}) if (has(w)) return "Portugu?s";
	for (auto *w : {"english", "ingles"}) if (has(w)) return "Ingl?s";
	for (auto *w : {"espanol", "espa?ol", "spanish"}) if (has(w)) return "Espanhol";
	for (auto *w : {"franc", "french"}) if (has(w)) return "Franc?s";
	for (auto *w : {"deutsch", "german", "alemao"}) if (has(w)) return "Alem?o";
	for (auto *w : {"italian"}) if (has(w)) return "Italiano";
	for (auto *w : {"japones", "??"}) if (has(w)) return "Japon?s";
	for (auto *w : {"chines", "??"}) if (has(w)) return "Chin?s";
	for (auto *w : {"russo", "???"}) if (has(w)) return "Russo";
	// content heuristics
	int pt = 0, en = 0, es = 0;
	for (auto *w : {"voce", "voc?", "nao", "n?o", "fale", "quem", "como", "sobre", "quero", "preciso", "ajuda", "ola", "ol?", "missao", "miss?o", "arma", "armadura"}) if (has(w)) pt++;
	for (auto *w : {" the ", " who ", " what ", " about ", " please ", " help ", " quest ", " weapon ", " armor ", "hello"}) if (has(w)) en++;
	for (auto *w : {"que", "quien", "sobre", "ayuda", "hola", "quiero", "mision"}) if (has(w)) es++;
	if (pt >= en && pt >= es && pt > 0) return "Portugu?s";
	if (es > pt && es >= en) return "Espanhol";
	if (en > 0) return "Ingl?s";
	for (unsigned char c : text) { if (c == 0xE3 || c == 0xE4) return "Portugu?s"; } // rough utf8 hint
	return "Ingl?s";
}

std::string NpcRole(const std::string &npc)
{
	if (npc == "Deckard Cain") return "sabio, identifica itens, conhece lendas e quests";
	if (npc == "Griswold") return "ferreiro, forja/repara/vende equipamentos";
	if (npc == "Pepin") return "curandeiro, cura e prepara pocoes";
	if (npc == "Adria") return "bruxa, magia, cajados e itens encantados";
	if (npc == "Ogden") return "taverneiro, rumores e acolhimento";
	if (npc == "Gillian") return "moradora, rumores e preocupacoes da vila";
	if (npc == "Farnham") return "bebado traumatizado, rumores confusos";
	if (npc == "Wirt") return "garoto mercador, negocia itens raros";
	return "habitante de Tristram";
}

std::string NpcSkills(const std::string &npc)
{
	if (npc == "Griswold") return "pode propor/forjar/reparar armas e armaduras; pode orientar sobre equipamento";
	if (npc == "Pepin") return "pode curar e preparar pocoes; pode diagnosticar males";
	if (npc == "Adria") return "pode encantar, recarregar cajados e falar de magia";
	if (npc == "Deckard Cain") return "pode identificar itens, orientar quests e revelar lendas";
	if (npc == "Wirt") return "pode oferecer item raro e negociar";
	return "pode conversar, dar rumores e orientar dentro de seu papel";
}

void LoadHistory(const std::string &npc)
{
	g_history.clear();
	std::ifstream in(MemoryPath(npc));
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty()) continue;
		ChatMessage m;
		m.role = ExtractJsonString(line, "role");
		m.text = ExtractJsonString(line, "text");
		m.actionType = ExtractJsonString(line, "actionType");
		m.actionDetail = ExtractJsonString(line, "actionDetail");
		if (!m.role.empty() && !m.text.empty()) g_history.push_back(std::move(m));
	}
	if (g_history.size() > 24) g_history.erase(g_history.begin(), g_history.end() - 24);
}

void AppendHistory(const std::string &npc, const ChatMessage &m)
{
	g_history.push_back(m);
	if (g_history.size() > 24) g_history.erase(g_history.begin(), g_history.end() - 24);
	std::ofstream out(MemoryPath(npc), std::ios::app);
	out << "{\"role\":\"" << JsonEscape(m.role) << "\",\"text\":\"" << JsonEscape(m.text)
	    << "\",\"actionType\":\"" << JsonEscape(m.actionType) << "\",\"actionDetail\":\"" << JsonEscape(m.actionDetail) << "\"}\n";
}

std::string BuildPrompt(const std::string &npc, const std::string &playerText)
{
	const std::string lang = DetectLanguage(playerText);
	std::ostringstream mem;
	int count = 0;
	for (const auto &m : g_history) {
		mem << (m.role == "player" ? "Jogador" : npc) << ": " << m.text << "\n";
		if (++count > 12) break;
	}
	std::ostringstream p;
	p << "Voce e " << npc << " em Diablo (1996), dentro de Tristram.\n";
	p << "Papel: " << NpcRole(npc) << "\n";
	p << "Habilidades: " << NpcSkills(npc) << "\n";
	p << "Idioma detectado do jogador: " << lang << ". Responda SEMPRE nesse idioma. Qualquer lingua.\n";
	p << "Liberdade: pode improvisar pensamentos, opinioes e planos, coerentes com o mundo de Diablo 1 e seu papel.\n";
	p << "Regras: nao cite IA/mod/codigo/computador; nao quebre a quarta parede; mantenha tom do personagem.\n";
	p << "Voce pode propor criar equipamento, curar, identificar, vender, orientar/mestrear quest ou conversar com outro NPC, mas apenas como intencao no campo action.\n";
	p << "Se voce disser que esta dando/criando/entregando um item ao jogador, use action.type=create_item e coloque o nome do item em action.detail (ex: espada, arco, pocao de mana, escudo).\n";
	p << "Memoria recente:\n" << (mem.str().empty() ? "(sem historico)\n" : mem.str());
	p << "Responda APENAS JSON valido: {\"speaker\":\"" << npc << "\",\"speech\":\"...\",\"action\":{\"type\":\"none|offer_service|create_item|heal|identify|quest_master|trade|rumor|talk_to_npc\",\"detail\":\"nome do item ou detalhe\",\"target_npc\":\"\"}}\n";
	p << "Jogador: " << playerText << "\n";
	return p.str();
}

#ifdef _WIN32
std::string HttpPostOllama(const std::string &jsonBody, std::string &err)
{
	err.clear();
	HINTERNET hSession = WinHttpOpen(L"AionDiablo/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession) { err = "WinHttpOpen falhou"; return {}; }
	HINTERNET hConnect = WinHttpConnect(hSession, L"127.0.0.1", 11434, 0);
	if (!hConnect) { WinHttpCloseHandle(hSession); err = "WinHttpConnect falhou"; return {}; }
	HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", L"/api/generate", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
	if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); err = "WinHttpOpenRequest falhou"; return {}; }

	std::wstring headers = L"Content-Type: application/json\r\n";
	BOOL ok = WinHttpSendRequest(hRequest, headers.c_str(), (DWORD)headers.size(), (LPVOID)jsonBody.data(), (DWORD)jsonBody.size(), (DWORD)jsonBody.size(), 0);
	if (!ok) { err = "WinHttpSendRequest falhou"; WinHttpCloseHandle(hRequest); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return {}; }
	if (!WinHttpReceiveResponse(hRequest, nullptr)) { err = "WinHttpReceiveResponse falhou"; WinHttpCloseHandle(hRequest); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return {}; }

	std::string response;
	DWORD dwSize = 0;
	do {
		dwSize = 0;
		if (!WinHttpQueryDataAvailable(hRequest, &dwSize) || dwSize == 0) break;
		std::vector<char> buf(dwSize);
		DWORD dwRead = 0;
		if (!WinHttpReadData(hRequest, buf.data(), dwSize, &dwRead)) { err = "WinHttpReadData falhou"; break; }
		response.append(buf.data(), dwRead);
		if (response.size() > 1024 * 1024) break; // safety cap
	} while (dwSize > 0);

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	WinHttpCloseHandle(hSession);
	return response;
}
#endif

bool ContainsAny(std::string_view text, std::initializer_list<std::string_view> needles)
{
	for (std::string_view needle : needles) {
		if (text.find(needle) != std::string_view::npos)
			return true;
	}
	return false;
}

/**
 * @brief Maps a free-form NPC item request to a safe, real Diablo item index.
 *
 * The mapping is intentionally conservative: it only returns items that exist in
 * the base item tables and can be created/placed by normal inventory code.
 */
_item_indexes GuessRequestedItemIndex(const std::string &npc, const std::string &requestText)
{
	const std::string text = ToLowerAscii(requestText);

	// Potions / consumables (common "give me something" requests).
	if (ContainsAny(text, { "mana", "blue potion", "pocao de mana", "poção de mana" })) {
		if (ContainsAny(text, { "full", "cheia", "maior", "grande" }))
			return IDI_FULLMANA;
		return IDI_MANA;
	}
	if (ContainsAny(text, { "heal", "life", "health", "cura", "vida", "pocao", "poção", "healing" })) {
		if (ContainsAny(text, { "full", "cheia", "maior", "grande" }))
			return IDI_FULLHEAL;
		return IDI_HEAL;
	}
	if (ContainsAny(text, { "elixir", "elixir" }))
		return IDI_SPECELIX;
	if (ContainsAny(text, { "scroll", "pergaminho" }))
		return IDI_PORTAL;
	if (ContainsAny(text, { "gold", "ouro", "dinheiro" }))
		return IDI_GOLD;

	// Weapons / equipment (restricted to safe, non-quest base item indexes).
	if (ContainsAny(text, { "bow", "arco" }))
		return IDI_SHORT_BATTLE_BOW;
	if (ContainsAny(text, { "staff", "cajado", "bastao", "bastão" }))
		return IDI_SHORTSTAFF;
	if (ContainsAny(text, { "dagger", "adaga", "faca" }))
		return IDI_BARDDAGGER;
	if (ContainsAny(text, { "axe", "machado", "mace", "hammer", "martelo", "clava", "club", "maça" }))
		return IDI_WARRCLUB;
	if (ContainsAny(text, { "sword", "espada", "lamina", "lâmina", "blade" }))
		return IDI_BARDSWORD;
	if (ContainsAny(text, { "shield", "escudo" }))
		return IDI_WARRSHLD;
	// Generic equipment requests fall back to a safe weapon for the smith.
	if (ContainsAny(text, { "armor", "armour", "armadura", "helm", "helmet", "elmo", "capacete", "ring", "anel", "amulet", "amuleto", "weapon", "arma", "equip" }))
		return IDI_BARDSWORD;

	// NPC-specific sensible defaults.
	if (npc == "Griswold")
		return IDI_BARDSWORD;
	if (npc == "Pepin")
		return IDI_HEAL;
	if (npc == "Adria")
		return IDI_MANA;
	if (npc == "Wirt")
		return IDI_GOLD;
	return IDI_HEAL;
}

/**
 * @brief Creates and places a real item in the player's inventory.
 *
 * Uses the normal item initialization path so the item has valid stats/name.
 * Returns the created item name, or empty string when it could not be placed.
 */
std::string GiveItemToPlayer(Player &player, _item_indexes idx, int level)
{
	Item item;
	GetItemAttrs(item, idx, level);
	SetupAllItems(player, item, idx, AdvanceRndSeed(), std::max(1, level), 1, true, false);
	item._iIdentified = true;
	item._iCreateInfo = idx;

	if (!CanFitItemInInventory(player, item))
		return {};

	if (AutoPlaceItemInInventory(player, item, true)) {
		// AutoPlaceItemInInventory copies into inventory; the generated name is stored on the item.
		const char *name = item._iIName[0] != '\0' ? item._iIName : item._iName;
		return std::string(name);
	}
	return {};
}

PendingResult DoAsk(const std::string &npc, const std::string &playerText)
{
	PendingResult r;
	r.npc = npc;
	r.playerText = playerText;
#ifndef _WIN32
	r.error = "AION chat suportado apenas no Windows neste build.";
	return r;
#else
	const std::string prompt = BuildPrompt(npc, playerText);
	std::ostringstream body;
	body << "{\"model\":\"qwen3.5:4b\",\"prompt\":\"" << JsonEscape(prompt) << "\",\"stream\":false,\"think\":false,\"format\":\"json\",\"options\":{\"temperature\":0.4,\"num_predict\":220}}";
	std::string err;
	std::string resp = HttpPostOllama(body.str(), err);
	if (!err.empty() || resp.empty()) {
		r.error = err.empty() ? "Resposta vazia do Ollama." : err;
		return r;
	}
	// Ollama wraps: {"response":"...json..."}
	std::string inner = ExtractJsonString(resp, "response");
	if (inner.empty()) inner = resp;
	r.speech = ExtractJsonString(inner, "speech");
	if (r.speech.empty()) r.speech = inner;
	r.actionType = ExtractNestedActionField(inner, "type");
	r.actionDetail = ExtractNestedActionField(inner, "detail");
	r.targetNpc = ExtractNestedActionField(inner, "target_npc");
	r.ok = true;
	return r;
#endif
}

/**
 * @brief Applies only safe, real game actions requested by the NPC.
 *
 * This never mutates quests or global story state. It only performs actions that
 * are reversible/benign in normal gameplay (heal, identify, place an item).
 */
void ApplySafeAction(const PendingResult &r)
{
	const std::string type = ToLowerAscii(r.actionType);
	Player &player = *MyPlayer;

	if (type == "heal" && g_activeNpcId == TOWN_HEALER) {
		player._pHitPoints = player._pMaxHP;
		player._pHPBase = player._pMaxHPBase;
		EventPlrMsg("Pepin cuidou de suas feridas.", UiFlags::ColorWhitegold);
		return;
	}

	if (type == "identify" && g_activeNpcId == TOWN_STORY) {
		bool identified = false;
		for (int i = 0; i < player._pNumInv; i++) {
			if (!player.InvList[i].isEmpty() && player.InvList[i]._iMagical != ITEM_QUALITY_NORMAL && !player.InvList[i]._iIdentified) {
				player.InvList[i]._iIdentified = true;
				identified = true;
				CalcPlrInv(player, true);
				EventPlrMsg(StrCat("Cain identificou: ", player.InvList[i]._iIName), UiFlags::ColorWhitegold);
				break;
			}
		}
		if (!identified)
			EventPlrMsg("Cain: nao encontrei item magico para identificar.", UiFlags::ColorWhite);
		return;
	}

	// Item creation is limited to NPCs whose role credibly provides items.
	const bool canCreateItem = g_activeNpcId == TOWN_SMITH || g_activeNpcId == TOWN_WITCH || g_activeNpcId == TOWN_HEALER
	    || g_activeNpcId == TOWN_STORY || g_activeNpcId == TOWN_PEGBOY;
	if (type == "create_item" && canCreateItem) {
		const std::string request = r.actionDetail.empty() ? r.playerText : r.actionDetail;
		const _item_indexes idx = GuessRequestedItemIndex(r.npc, request);
		const int level = std::clamp(static_cast<int>(player.getCharacterLevel()), 1, 30);
		const std::string createdName = GiveItemToPlayer(player, idx, level);
		if (!createdName.empty()) {
			CalcPlrInv(player, true);
			EventPlrMsg(StrCat(r.npc, " entregou: ", createdName), UiFlags::ColorWhitegold);
		} else {
			EventPlrMsg(StrCat(r.npc, ": nao consegui colocar o item no inventario (sem espaco)."), UiFlags::ColorRed);
		}
		return;
	}

	// quest_master / trade / rumor / talk_to_npc: narrative intent only (no unsafe engine mutation).
}

void StartAsyncAsk(std::string npc, std::string playerText)
{
	if (g_busy.exchange(true)) return;
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_status = "Pensando...";
	}
	std::thread([npc = std::move(npc), playerText = std::move(playerText)]() {
		PendingResult r = DoAsk(npc, playerText);
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_pending = std::move(r);
		}
		g_busy.store(false);
	}).detach();
}

} // namespace

void InitFromEnv() {}

void SetActiveTowner(_talker_id type)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_activeNpcId = type;
	g_activeNpc = NpcNameForId(type);
	LoadHistory(g_activeNpc);
	g_status.clear();
}

void PollPendingResponse()
{
	std::optional<PendingResult> r;
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		if (!g_pending.has_value()) return;
		r = std::move(g_pending);
		g_pending.reset();
	}
	if (!r.has_value()) return;
	if (!r->ok) {
		std::lock_guard<std::mutex> lock(g_mutex);
		g_status = "Erro: " + r->error;
		EventPlrMsg(StrCat("AION: ", r->error), UiFlags::ColorRed);
		return;
	}
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		AppendHistory(r->npc, { "player", r->playerText, "", "" });
		AppendHistory(r->npc, { "npc", r->speech, r->actionType, r->actionDetail });
		// Keep the full response visible in the FreeChat screen until Enter.
		g_pendingReply = StrCat(r->npc, ": ", r->speech);
		g_status.clear();
	}
	ApplySafeAction(*r);
}

bool IsBusy() { return g_busy.load(); }

std::string GetActiveNpcName()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_activeNpc;
}

std::string GetStatus()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_status;
}

std::vector<std::string> GetHistoryPreview(size_t maxItems)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	std::vector<std::string> out;
	const size_t n = g_history.size();
	const size_t start = n > maxItems ? (n - maxItems) : 0;
	for (size_t i = start; i < n; i++) {
		const auto &m = g_history[i];
		out.push_back((m.role == "player" ? std::string("Voce: ") : (g_activeNpc + ": ")) + m.text);
	}
	return out;
}

std::string GetPendingResponseText()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_pendingReply;
}

bool HasPendingResponse()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return !g_pendingReply.empty();
}

void AcknowledgePendingResponse()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_pendingReply.clear();
}

void OpenChatPrompt()
{
	std::string npc;
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		if (g_busy.load()) return;
		npc = g_activeNpc;
	}
	OpenTextPrompt(StrCat("Falar com ", npc), 180, [npc](std::optional<std::string> result) {
		if (!result.has_value()) return;
		std::string text = *result;
		while (!text.empty() && (text.back() == ' ' || text.back() == '\n' || text.back() == '\r' || text.back() == '\t')) text.pop_back();
		const size_t start = text.find_first_not_of(" \n\r\t");
		if (start == std::string::npos) return;
		text = text.substr(start);
		EventPlrMsg(StrCat("Voce: ", text), UiFlags::ColorWhite);
		StartAsyncAsk(npc, text);
	});
}

std::string DebugAsk(const std::string &npc, const std::string &text)
{
	PendingResult r = DoAsk(npc, text);
	if (!r.ok) return r.error;
	return r.speech;
}

} // namespace aion
} // namespace devilution
