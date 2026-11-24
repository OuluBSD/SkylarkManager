#ifndef _reference_ManagerSkylark_EngineComposition_h_
#define _reference_ManagerSkylark_EngineComposition_h_

#include <Core/Core.h>
#include <WebEngine/Host.h>
#include <WebEngine/CommandConsole.h>
#include <Atlas/AtlasSite.h>
#include <MultiAtlas/MultiAtlasSite.h>
#include <Channels/ChannelsSite.h>
#include <Financials/FinancialsSite.h>
#include <MetaAccount/MetaAccountSite.h>
#include <PrivateHubWorkspace/PrivateHubSite.h>
#include <Science/ScienceSite.h>
#include <Science/ScienceService.h>
#include <TaskFoundry/TaskFoundrySite.h>
#include <YouTubePlanner/YouTubePlannerSite.h>
#include <Company/CompanyComposed.h>
#include <Company/CompanySite.h>
#include <WebAppHost/WebAppHost.h>

NAMESPACE_UPP

// Ports and data locations for the engine sites composed into this process.
struct EngineComposition {
	int    privatehub_port = 18211;
	int    science_port = 18212;
	int    taskfoundry_port = 18213;
	int    meta_port = 18214;
	int    channels_port = 18215;
	int    financials_port = 18216;
	int    atlas_port = 18217;
	int    youtubeplanner_port = 18218;
	int    company_port = 18219;
	int    multiatlas_port = 18219;
	String public_host;               // address clients use for site links; never loopback (see ResolvePublicHost)
	bool   enable_meta_sso = false;   // --enable-meta-sso: opt-in MetaAccount SSO (task 039)
	// The read-only AgentIPC bridge (Channels). Empty strings keep the
	// defaults of AgentIpcConfig / AgentIpcDefaultClientArgv().
	String agentipc_direct = "127.0.0.1:7440";
	String agentipc_server = "skylark";
	String agentipc_user = "channels";
	String agentipc_python;
	String agentipc_client;
	String agentipc_home;
	String privatehub_workspace; // checkouts root (default ~/Dev)
	String science_corpus;       // flat corpus + article sidecars (default ~/Dev/AnthologyPrivate/site/data)
	String company_root;         // Company store root (default <site_dir>/engine/company)
	Vector<String> company_repos; // repositories Company may propose against; empty permits none

	static EngineComposition Defaults();
};

// Backends the composed sites borrow. Owned by the application object so they
// are destroyed in main, not during static teardown after the engine is gone.
struct EngineSiteBackends {
	One<WebGrants>                  grants;
	One<WebServer>                  webapps;   // the registered webapps composed by ComposeWebApps
};

// Creates the PrivateHub, Science, TaskFoundry and MetaAccount engine sites,
// opens the composed Company module, binds the listener ports, registers the
// broker services (privatehub, science, company, meta), and creates the grant
// store under <site_dir>/engine. Called once, before the app runs, for the
// real server. Returns false, with error set, when a composed store cannot be
// opened.
bool ComposeEngineSites(WebEngineHost& host, EngineSiteBackends& owned, const String& site_dir,
                        const EngineComposition& cfg, String& error);
// Composes the registered webapps (atlas, multiatlas, financials, youtubeplanner) through
// WebServer, after ComposeEngineSites: same ports, origins, trusted peers and grant store.
// stock_port is the stock listener; the cfg ports are the --<site>-port values.
bool ComposeWebApps(WebEngineHost& host, EngineSiteBackends& owned, int stock_port, const String& site_dir,
                    const EngineComposition& cfg, String& error);
// Resolves the address other machines use to reach this host: the flag value,
// else MANAGERSKYLARK_PUBLIC_HOST, else the detected LAN IPv4. Loopback is refused.
bool ResolvePublicHost(const String& flag_value, String& host, String& error);
bool ResolvePortalExternalOrigin(const String& public_host, int port, String& origin, String& error);
bool IsTrustedManagerProxyPeer(const String& peer);

// Creates or updates a PrivateHub account (role "member") on the composed
// PrivateHub site. Requires ComposeEngineSites to have run.
// role is the one PrivateHub role given to the account; "member" may author, anything else may read only.
bool SetPrivateHubPassword(const String& username, const String& password, String& error,
                           const String& role = "member");

// Creates or resets a Science account with the science-author role, which is
// what authoring needs. Requires ComposeEngineSites to have run.
bool SetScienceUserPassword(const String& username, const String& password, String& error);

// Creates or updates a TaskFoundry account (role "member") on the composed
// TaskFoundry site. Requires ComposeEngineSites to have run.
bool SetTaskFoundryPassword(const String& username, const String& password, String& error);

// Creates or updates a MetaAccount account on the composed meta site (the
// ecosystem identity a client site links to for consent).
// Requires ComposeEngineSites to have run.
bool SetMetaAccountPassword(const String& username, const String& password, String& error);

// Creates or updates a Channels viewer account on the composed channels site
// (read-only frontend). Requires ComposeEngineSites to have run.
bool SetChannelsPassword(const String& username, const String& password, String& error);

// Creates or updates a Financials account (role "viewer", or "finance" via
// the financials role flag). Requires ComposeEngineSites to have run.
bool SetFinancialsPassword(const String& username, const String& role,
                           const String& password, String& error);

// Creates or updates an Atlas account on the composed atlas site. The role
// "admin" may edit maps; any other role reads only. Requires ComposeEngineSites.
bool SetAtlasPassword(const String& username, const String& role, const String& password, String& error);
bool SetAnnotatePassword(const String& username, const String& role, const String& password, String& error);
bool SetReviewPassword(const String& username, const String& role, const String& password, String& error);
// VideoFeed (videofeed site, port 18440): roles viewer (watch, speed/pause/step) and admin (also channels, stop).
bool SetVideoFeedPassword(const String& username, const String& role, const String& password, String& error);
// Assistant (assistant site, port 18460): roles viewer and admin may both analyze game states.
bool SetAssistantPassword(const String& username, const String& role, const String& password, String& error);
// GuiParser (guiparser site, port 18450): roles viewer (watch, tune the detector) and admin (also start / stop the feed).
bool SetGuiParserPassword(const String& username, const String& role, const String& password, String& error);

// Creates or updates a MultiAtlas account. The "admin" role may administer
// every ensemble; registry editor names continue to scope non-admin writes.
bool SetMultiAtlasPassword(const String& username, const String& role,
                           const String& password, String& error);

// Creates or updates a Company user (the Company record and its WebAccounts
// login) with one role, through the store of the composed Company webapp. Requires the
// webapps to have been composed (ComposeWebApps).
bool SetCompanyPassword(WebServer& ws, const String& username, const String& role,
                        const String& password, String& error);

// Engine gateway handler ids: the SKYLARK catch-alls in WebEngine/Host.cpp.
bool IsEngineGatewayHandler(const String& handler_id);

END_UPP_NAMESPACE

#endif
