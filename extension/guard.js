// What is allowed. Nothing here can be changed by a request that comes through the bridge.

/// Closed for good. An entry closes the host and everything under it.
export const CLOSED = {
    "Stores of extensions": ["chromewebstore.google.com", "chrome.google.com", "microsoftedge.microsoft.com", "addons.mozilla.org"],
    "Password managers": ["passwords.google.com", "1password.com", "1password.ca", "1password.eu", "bitwarden.com", "bitwarden.eu", "lastpass.com", "dashlane.com", "keepersecurity.com", "keepersecurity.eu",
        "nordpass.com", "pass.proton.me", "enpass.io", "roboform.com", "zohovault.com", "vault.zoho.com", "passbolt.com", "psono.com", "logmeonce.com", "stickypassword.com", "authy.com",
        "keeper.io", "padloc.app", "heylogin.com", "passky.org", "aliasvault.net", "teampassword.com", "delinea.com"],
    "Banks": ["b.br", "bank", "itau.com.br", "bradesco.com.br", "banco.bradesco", "bb.com.br", "santander.com.br", "santander.com", "santander.co.uk", "caixa.gov.br", "nubank.com.br", "inter.co", "bancointer.com.br",
        "c6bank.com.br", "btgpactual.com", "sicoob.com.br", "sicredi.com.br", "safra.com.br", "banrisul.com.br", "original.com.br", "bancopan.com.br", "neon.com.br", "next.me", "xpi.com.br", "rico.com.vc", "bmgmoney.com",
        "bancobmg.com.br", "daycoval.com.br", "bv.com.br", "chase.com", "bankofamerica.com", "wellsfargo.com", "citi.com", "citibank.com", "capitalone.com", "usbank.com", "americanexpress.com", "discover.com", "schwab.com",
        "fidelity.com", "hsbc.com", "hsbc.co.uk", "barclays.co.uk", "barclays.com", "lloydsbank.com", "natwest.com", "monzo.com", "starlingbank.com", "revolut.com", "n26.com", "ing.com", "bbva.com", "bbva.es", "bbva.mx",
        "caixabank.es", "bancosantander.es", "deutsche-bank.de", "commerzbank.de", "bnpparibas.com", "bnpparibas.net", "credit-agricole.fr", "cgd.pt", "millenniumbcp.pt", "novobanco.pt",
        // Those whose name does not say it. saysMoney finds the others.
        "pnc.com", "td.com", "tdbank.com", "ally.com", "robinhood.com", "truist.com", "regions.com", "key.com", "huntington.com", "mtb.com", "53.com", "bmo.com", "rbc.com", "rbcroyalbank.com", "cibc.com", "desjardins.com", "tangerine.ca", "simplii.com", "wealthsimple.com",
        "navyfederal.org", "penfed.org", "becu.org", "usaa.com", "sofi.com", "chime.com", "varomoney.com", "current.com", "marcus.com", "synchrony.com", "vanguard.com", "etrade.com", "interactivebrokers.com", "merrilledge.com", "ml.com", "webull.com", "wealthfront.com",
        "betterment.com", "acorns.com", "troweprice.com", "morganstanley.com", "goldmansachs.com", "jpmorgan.com", "halifax.co.uk", "tsb.co.uk", "nationwide.co.uk", "rbs.co.uk", "firstdirect.com", "virginmoney.com", "metrobankonline.co.uk", "ybs.co.uk", "hl.co.uk", "trading212.com",
        "etoro.com", "aib.ie", "ptsb.ie", "dkb.de", "ing.de", "comdirect.de", "traderepublic.com", "scalable.capital", "societegenerale.fr", "labanquepostale.fr", "boursorama.com", "lcl.fr", "creditmutuel.fr", "cic.fr", "caisse-epargne.fr", "fortuneo.fr", "qonto.com",
        "bancsabadell.com", "bankinter.com", "abanca.com", "ibercaja.es", "laboralkutxa.com", "imagin.com", "bpinet.pt", "creditoagricola.pt", "moey.pt", "intesasanpaolo.com", "unicredit.it", "unicreditgroup.eu", "bper.it", "mps.it", "bnl.it", "bancamediolanum.it", "postepay.it", "abnamro.nl", // codespell:ignore imagin
        "ing.nl", "bunq.com", "triodos.nl", "kbc.be", "belfius.be", "argenta.be", "ubs.com", "postfinance.ch", "zkb.ch", "bawag.at", "nordea.com", "nordea.fi", "nordea.se", "nordea.dk", "nordea.no", "seb.se", "handelsbanken.se", "handelsbanken.com", "dnb.no", "pkobp.pl", "ipko.pl",
        "pekao.com.pl", "nab.com.au", "westpac.com.au", "anz.com", "anz.com.au", "stgeorge.com.au", "bankwest.com.au", "macquarie.com", "asb.co.nz", "bnz.co.nz", "sbi.co.in", "onlinesbi.sbi", "dbs.com", "dbs.com.sg", "ocbc.com", "uobgroup.com", "uob.com.sg", "smbc.co.jp", "mufg.jp",
        "banorte.com", "banamex.com", "citibanamex.com", "nu.com.mx", "nu.com.co", "davivienda.com", "galicia.ar", "uala.com.ar", "viabcp.com", "bci.cl", "itau.com", "bradesco", "digio.com.br", "sofisa.com.br", "sofisadireto.com.br", "modalmais.com.br", "genialinvestimentos.com.br", "clear.com.br",
        "avenue.us", "warren.com.br", "toroinvestimentos.com.br", "nomadglobal.com", "cora.com.br", "contasimples.com", "bnb.gov.br", "banestes.com.br", "banese.com.br", "brb.com.br", "cresol.com.br", "unicred.com.br", "ailos.coop.br", "viacredi.coop.br"],
    "Payments and money": ["paypal.com", "stripe.com", "stripe.network", "link.com", "wise.com", "mercadopago.com", "mercadopago.com.br", "pagseguro.uol.com.br", "pagbank.com.br", "picpay.com", "ame.com.br", "asaas.com", "iugu.com",
        "pagar.me", "cielo.com.br", "userede.com.br", "getnet.com.br", "stone.com.br", "adyen.com", "braintreegateway.com", "braintreepayments.com", "squareup.com", "klarna.com", "affirm.com", "afterpay.com", "venmo.com",
        "cash.app", "pay.google.com", "payments.google.com", "wallet.google.com", "pay.amazon.com", "payoneer.com", "skrill.com", "westernunion.com", "remitly.com", "checkout.com", "coinbase.com", "binance.com", "kraken.com",
        "mercadobitcoin.com.br", "crypto.com", "blockchain.com", "metamask.io", "mercadopago.com.ar", "mercadopago.com.mx", "mercadopago.com.co", "mercadopago.com.uy", "mercadopago.com.pe", "mercadopago.cl", "zellepay.com", "zelle.com", "plaid.com", "bill.com", "gocardless.com", "mollie.com",
        "worldpay.com", "paysafe.com", "authorize.net", "2checkout.com", "paddle.com", "payu.com", "razorpay.com", "paytm.com", "phonepe.com", "alipay.com", "transferwise.com", "moneygram.com", "xoom.com", "worldremit.com", "interac.ca", "sezzle.com", "clearpay.co.uk", "card.apple.com",
        "satispay.com", "blik.com", "vipps.no", "mobilepay.dk", "swish.nu", "mbway.pt", "sumup.com", "sumup.com.br", "infinitepay.io", "ton.com.br", "pagseguro.com.br", "vindi.com.br", "ebanx.com", "dlocal.com", "efipay.com.br", "sejaefi.com.br", "gerencianet.com.br", "celcoin.com.br",
        "recargapay.com.br", "99pay.com.br", "safrapay.com.br", "gemini.com", "bitstamp.net", "okx.com", "bybit.com", "kucoin.com", "bitfinex.com", "bitso.com", "foxbit.com.br", "novadax.com.br", "ledger.com", "trezor.io", "phantom.com", "phantom.app", "trustwallet.com", "exodus.com", "uniswap.org"],
};
const CLOSED_HOSTS = Object.values(CLOSED).flat();

/// Parts of a host, between its dots and without hyphens, that say what it is as a whole.
const MONEY_PARTS = /^(bank|e?banking|(net|internet|online|home|mobile|web|phone|digital|my|personal|business|corporate|secure)banking|ibank|pay|payments?|pagamentos?|pagos|wallet|bitwarden|vaultwarden|passbolt|keeweb|1password|lastpass|dashlane)$/;
/// Beginnings and ends that names of banks have, and the ordinary words that have them too. A word in the middle says nothing.
const BANK_NAMES = /^bankof|bank$|^banco|banco$|^banque(?!t)|sparkasse|raiffeisen|creditunion$|fcu$/;
const NO_BANK = new RegExp("(food|blood|plasma|data|image|photo|picture|video|audio|sound|sample|stock|font|icon|text|word|phrase|question|test|exam|quiz|item|problem|knowledge|idea|story|recipe|joke|talent|job|skill|time|memory|brain|bio|gene|tissue|organ|eye|milk|sperm|egg|seed|toy|tool|parts|clothes|diaper|baby|"
    + "power|battery|solar|river|sand|snow|fog|cloud|piggy|world|bur|eu|em|clyde|mill|south|north|left|right|out|mounte|fair|hal)bank$"
    + "|^bancos(de|$)|^bancode(imagen|dados|datos|serie|sangue|sangre|talento|questoe|pregunta|alimento|leite|leche|prova|tese|foto|tempo|tiempo|hora|ideia|idea|iten|curriculo|emprego|vaga|palavra|jogo|semente|olho|osso|madeira|madera|jardi)|tabanco$"); // codespell:ignore serie,tese,foto,iten
/// If the name of a host says that it is a bank, a payment page or a password manager.
const saysMoney = host => host.split(".").slice(0, -1).map(part => part.replaceAll("-", "")).some(part => MONEY_PARTS.test(part) || (BANK_NAMES.test(part) && !NO_BANK.test(part)));
/// Letters after the host of an address that are not asked about.
const SHORT_ADDRESS = 150, SHORT_HOST = 80;

/// A host as the lists have it: without the dot that may end it.
export const plainHost = host => host.toLowerCase().replace(/\.+$/, "");
const isUnder = (host, entry) => host === entry || host.endsWith(`.${entry}`);

/// An address of this computer or of the network around it. The parser of addresses has already made 127.1 and 0x7f000001 plain.
export function isLocal(host) {
    host = plainHost(host).replace(/^\[|\]$/g, "");
    if (host.includes(":")) return /^(::|f[cd]|fe[89ab])/.test(host) || host.includes("ffff:");
    // Also a name that has the address in it: 127.0.0.1.nip.io.
    const parts = /(?:^|[.-])(\d{1,3})[.-](\d{1,3})[.-](\d{1,3})[.-](\d{1,3})(?=[.-]|$)/.exec(host)?.slice(1).map(Number);
    if (parts?.every(part => part <= 255)) {
        const [a, b] = parts;
        if (a === 0 || a === 10 || a === 127 || a >= 224 || (a === 100 && b >= 64 && b < 128) || (a === 169 && b === 254) || (a === 172 && b >= 16 && b < 32) || (a === 192 && b === 168)) return true;
    }
    return !host.includes(".") || /\.(localhost|local|lan|internal|intranet|home|corp|arpa)$/.test(host);
}

const leadsHome = new Set();
/// Remembers if a host with an ordinary name was answered by this computer or its network. Behind a proxy the address is the one of
/// the proxy and says nothing of the site: its port is another one.
export function learnAddress(address, ip, port) {
    if (!ip || !URL.canParse(address)) return;
    const url = new URL(address), own = Number(url.port) || (/s:$/.test(url.protocol) ? 443 : 80);
    leadsHome[port === own && isLocal(ip) ? "add" : "delete"](plainHost(url.host));
}

/// What the person typed as a site, as a host. Empty when it is none.
export function hostFrom(text) {
    try {
        return plainHost(new URL(/^[a-z]+:\/\//i.test(text.trim()) ? text.trim() : `https://${text.trim()}`).host);
    } catch {
        return "";
    }
}

/// Why this address is closed. Nothing when it is open. `local` is the host that the person can allow.
export function closedFor(address, rules) {
    let url;
    try {
        url = new URL(address);
    } catch {
        return {why: "It is not a whole address, such as https://example.com"};
    }
    if (url.href === "about:blank") return null;
    if (url.protocol === "file:") return rules.files ? null : {why: "Files of this computer are closed. The person can open them in the settings of the extension"};
    if (url.protocol !== "http:" && url.protocol !== "https:") return {why: `Addresses that begin with ${url.protocol} are closed`};
    const host = plainHost(url.hostname), isHere = isLocal(host);
    // One on this computer is what the person builds.
    if (CLOSED_HOSTS.some(entry => isUnder(host, entry)) || (!isHere && saysMoney(host))) return {why: `${host} is closed for good: stores of extensions, password managers, banks and payments are never opened to an agent`};
    if ((rules.closed ?? []).some(entry => isUnder(plainHost(url.host), entry) || isUnder(host, entry))) return {why: `The person closed ${host}`};
    if ((isHere || leadsHome.has(plainHost(url.host))) && !(rules.local ?? []).includes(plainHost(url.host))) return {why: `${url.host} is an address of this computer or of its network, and the person did not allow it`, local: plainHost(url.host)};
    return null;
}

/// If an address to another site can carry what was read before.
export function carriesData(address, from) {
    const url = new URL(address);
    let site = "";
    try {
        site = new URL(from).host;
    } catch {
        // a new tab comes from nowhere
    }
    if (url.host === site) return false;
    let rest = url.pathname + url.search + url.hash + url.username + url.password;
    try {
        rest = decodeURIComponent(rest);
    } catch {
        // it stays as it is written
    }
    return url.host.length > SHORT_HOST || rest.length > SHORT_ADDRESS || /[^\s/@]+@[^\s/@]+\.[a-z]/i.test(rest) || /(\d[\s.-]?){8}/.test(rest + url.hostname);
}

/// Files with keys or passwords, by their whole path. They never go to a page.
const KEY_FILES = new RegExp("(^|[\\\\/])(\\.env(?!\\.(example|sample|template|dist)$)(\\.[^\\\\/]*)?|[^\\\\/]*\\.(env|pem|key|pfx|p12|ppk|jks|keystore|kdbx?|ovpn)|id_(rsa|dsa|ecdsa|ed25519)(_sk)?|\\.(npmrc|pypirc|netrc|pgpass|git-credentials|htpasswd)|_netrc|"
    + "credentials?(\\.\\w+)?|secrets?\\.(json|ya?ml|toml)|(auth|tokens?)\\.json|client_secret[^\\\\/]*\\.json|service[-_]?account[^\\\\/]*\\.json|login data|cookies|local state|key4\\.db|logins\\.json|wallet\\.dat)$|[\\\\/]\\.(ssh|aws|gnupg|azure|kube|docker)[\\\\/]", "i");
export const isKeyFile = ({path, data}) => KEY_FILES.test(path) || atob(data).includes("PRIVATE KEY-----");

/// For the log: an address without what can be a secret in it.
export function addressForLog(address) {
    try {
        const url = new URL(address);
        return url.protocol === "file:" ? "file:" : url.origin + url.pathname.slice(0, 120);
    } catch {
        return "";
    }
}

// ─── What the person is asked about ─────────────────────────────────────────

/// Words in lower case and without accents. Those of a kind are looked for as whole words.
const KINDS = {
    buy: "buy|purchase|order now|place (your |the )?order|complete (the )?order|check ?out|pay|subscribe|start (your |my )?(free )?trial|donate|place bid|book now|book|reserve|upgrade|renew|transfer|withdraw|"
        + "comprar|compre|compra|finalizar|concluir|fechar pedido|fazer pedido|pagar|pague|pagamento|assinar|assine|contratar|doar|doe|reservar|reserve|renovar|transferir|sacar|pix|suscribirse|suscribir|donar|realizar pedido", // codespell:ignore compre
    delete: "delete|remove|erase|discard|trash|wipe|destroy|deactivate|unsubscribe|unfollow|uninstall|revoke|reset|cancel (my |the |your )?(subscription|order|plan|account|membership)|close (my |the |your )?account|leave|"
        + "excluir|exclua|apagar|remover|deletar|descartar|lixeira|limpar|desativar|desinscrever|desinstalar|revogar|redefinir|encerrar|cancelar (a |o |minha |meu )?(assinatura|pedido|plano|conta|compra)|sair do grupo|" // codespell:ignore meu
        + "eliminar|borrar|quitar|cancelar (la |el |mi )?(suscripcion|pedido|cuenta)",
    publish: "publish|post|tweet|repost|retweet|comment|release|deploy|merge|commit|push|go live|make (it |this )?public|tornar public[oa]|hacer public[oa]|publicar|publique|postar|poste|comentar|comente|divulgar|lancar|repostar|transmitir",
    send: "send|reply|reply all|submit|share|forward|invite|report (abuse|spam|user|post)|apply now|enviar|envie|responder|responda|compartilhar|compartilhe|encaminhar|convidar|mandar|denunciar|candidatar|cadastrar|compartir|reenviar|invitar|call|ligar",
    permit: "allow|authorize|authorise|grant|approve|permit|give access|connect|link account|install|enable|permitir|autorizar|aprovar|conceder|liberar|dar acesso|conectar|vincular|instalar|ativar|habilitar|aprobar|activar",
    accept: "accept|accept all|agree|i agree|consent|confirm|sign(?! ?(in|up|on|out))|got it|aceitar|aceito|aceite|concordar|concordo|consentir|confirmar|confirmo|confirme|aceptar|acepto|de acuerdo|firmar|yes|sim|si|ok|okay",
    change: "save|salvar|salve|guardar|gravar|add(?! to (cart|bag|basket))|adicionar(?! (ao|a) (carrinho|sacola|cesta))|anadir(?! (al|a la) (carrito|cesta))|agregar(?! al carrito)|incluir|create|criar|crear|generate|gerar|generar",
};
const PATTERNS = Object.entries(KINDS).map(([kind, words]) => [kind, new RegExp(`(^|[^a-z0-9])(${words})([^a-z0-9]|$)`)]);
const HARMLESS = /(^|[^a-z])(log ?in|sign ?in|entrar|acessar|iniciar sesion|next|proximo|proxima|avancar|siguiente|continue|continuar|search|buscar|busca|pesquisar|pesquisa|filter|filtrar|apply|aplicar|preview|visualizar)([^a-z]|$)/; // codespell:ignore sesion
const WORDS_OF_A_LINK = 4, LONGEST_NAME = 100;
export const SAYS = {
    buy: "Buy, pay or subscribe", delete: "Delete, remove or cancel something", publish: "Publish something", send: "Send something", permit: "Give access or allow something",
    accept: "Accept or confirm something", change: "Save, add or create something", shortcut: "Press a shortcut of the page", unknown: "Press something without a name", upload: "Upload files of this computer", download: "Download a file", local: "Open an address of your computer or network", address: "Open an address that can carry data",
};

const plain = text => (text ?? "").normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase().replace(/\s+/g, " ").trim();

/// The kind of a thing by its name. Nothing when it is harmless.
function kindOfName(target) {
    const name = plain(target.name).slice(0, LONGEST_NAME);
    if (target.isLink && name.split(" ").length > WORDS_OF_A_LINK) return null; // the title of an article
    if (!target.isControl && plain(target.name).length > LONGEST_NAME) return null; // a part of the page
    const kind = PATTERNS.find(([, pattern]) => pattern.test(name))?.[0] ?? null;
    return kind === "change" && target.isLink ? null : kind; // it only opens the page for that
}

/// What a click on this thing can do that the person has to say yes to.
export function kindOfClick(target) {
    if (target.isField && !target.isCheck) return null;
    const kind = kindOfName(target);
    if (kind) return kind;
    if (target.isButton && !plain(target.name)) return "unknown";
    if (target.isSubmit && target.form?.isPost && !target.form.isSearch && !HARMLESS.test(plain(target.name))) return "send";
    return null;
}

/// Letters that change only the text with ctrl: all, bold, italic, underline, redo, undo.
const OF_TEXT = /^[abiuyz]$/i;

/// The same for a key. `target` is what has the focus, and nothing when that is the page.
export function kindOfKey(key, modifiers, target) {
    const isWriting = !!target?.isField && !target.isCheck;
    if (key === "Enter" || (key === " " && !isWriting)) {
        if (!target) return null;
        if (!isWriting) return kindOfClick(target);
        if (target.isSearch || target.form?.isSearch) return null;
        return target.isMultiline && modifiers.shift && !modifiers.ctrl ? null : "send"; // pages send with a script, so the form says nothing
    }
    if ((key === "Delete" || key === "Backspace") && !isWriting) return "delete";
    if (key.length > 1 || key === " ") return null;
    if (modifiers.ctrl && !modifiers.alt) return key.toLowerCase() === "s" ? "change" : OF_TEXT.test(key) ? null : "shortcut";
    return modifiers.alt || !isWriting ? "shortcut" : null;
}
