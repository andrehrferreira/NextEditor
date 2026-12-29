// What a click or a key does, by the words of the page. The person is asked only when it buys or deletes, so both faults count: silence
// about one of them, and a question about anything else. The words are English, Portuguese and Spanish, in lower case and without accents.

/// The kinds that ask. All others are only written in the log.
export const ASKS = new Set(["buy", "delete", "local"]);
export const SAYS = {buy: "Buy, pay or subscribe", delete: "Delete, remove or cancel something", local: "Open an address of your computer or network"};

const plain = text => (text ?? "").replaceAll("’", "'").normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase().replace(/\s+/g, " ").trim();
const words = text => new RegExp(`(?<![a-z0-9])(?:${text})(?![a-z0-9])`);
const THE = "(?:(?:the|this|that|these|my|your|our|an?|all|o|os|as|esta?|meus?|minhas?|seus?|suas?|uma?|el|la|los|las|mi|tus?|su|unas?|todos|todas) )*";

const PRICE = "(?:(?:us|r|a|c|mx)?[$€£¥₹] ?\\d|\\d ?[€£$]|\\b(?:usd|eur|brl|gbp|mxn|ars) ?\\d|\\d ?(?:usd|eur|brl|gbp|reais|euros?|dollars?|dolares|pesos)\\b)";
const HAS_PRICE = new RegExp(PRICE);

// ─── Names that say it ──────────────────────────────────────────────────────

const BUYS = words(`buy(?! (guide|side)\\b)|(?<!(verified|past|previous|last|recent) )purchase(?! (history|orders?|details|list|price|guide|protection|date|requests?|options|id|number|receipts?)\\b)`
    + `|pay(?! (attention|rates?|stubs?|slips?|gap|scale|range|grade|period)\\b)|(place|submit|complete|confirm|finish|finali[sz]e|send) ${THE}(order|purchase|payment|checkout|booking|reservation|bid|bet|donation)|order (now|online|today|again)|bid now`
    + `|(make|add) ${THE}(payment|donation|deposit|funds|money|credits)|top up`
    + `|comprar|compre|pagar|pague|encomendar|apostar|aposte|(finalizar|concluir|confirmar|fechar|efetuar|realizar|fazer|completar|enviar) ${THE}(compra|pedido(?! de\\b)|pagamento|encomenda|doacao|aposta|lance|transferencia|pix|reserva)` // codespell:ignore compre
    + `|dar ${THE}lance|adicionar (saldo|creditos|fundos)|recarregar ${THE}(celular|saldo|creditos)`
    + `|(finalizar|confirmar|completar|realizar|hacer|tramitar|enviar|efectuar) ${THE}(compra|pedido(?! de\\b)|pago|reserva|donacion|apuesta|puja|transferencia)|pujar|anadir (saldo|fondos)|recargar (saldo|creditos)`
    + `|acheter|payer|passer ${THE}commande|kaufen|bezahlen|(zahlungspflichtig|jetzt) bestellen|acquista|paga ora|kopen|betalen`);
/// A link with such a name only opens the page for it, where the button asks.
const OPENS_A_SALE = words(`check ?out(?! (our|the|this|these|my|more|a|an|new|file|code|branch|revision|commit)\\b)|donate|(start|begin|try) ${THE}(\\d+[- ]days? )?(free )?(\\w+ )?trial|(book|reserve) now|(book|reserve) ${THE}(room|flight|hotel|table|ticket|seat|stay|trip|car|tour)s?`
    + `|upgrade (now|(${THE}(plan|account|subscription|membership))|to (\\w+ )?(pro|premium|plus|business|team|enterprise|max|paid))|renew ${THE}(subscription|plan|domain|membership|license)|subscribe (now|to (\\w+ )?(pro|premium|plus|plan))`
    + `|doar|doe|donar|contratar|contrate|reservar (agora|ahora|${THE}(quarto|mesa|hotel|passagem|voo|habitacion|vuelo|billete))|(assinar|assine) (agora|ja|${THE}(plano|premium|pro|plus))|renovar ${THE}(assinatura|plano|dominio|suscripcion|plan)|(suscribirse|suscribete) (ahora|al? (plan|premium|pro))`);
/// These buy only where a price or an order is near.
const BUYS_THERE = words("subscribe|upgrade|renew|reserve|book|order(?! by\\b)|reorder|transfer|withdraw|bid|rent|hire|enroll|join|sponsor|tip|pledge|invest|assinar|assine|inscrever-se|reservar|renovar|transferir|sacar|pix|alugar|aderir|recarregar|suscribirse|suscribete|suscribir|alquilar|retirar|ordenar(?! por\\b)");
const WITH_PRICE = words("get|unlock|activate|start|claim|support|gift|send|choose|liberar|ativar|desbloquear|activar");

const DELETES = words(`delete(_\\w+)?|erase|destroy|wipe|purge|shred|discard|uninstall|revoke|truncate|drop ${THE}(table|database|collection|column|index|schema)|(move|send)( [\\w-]+){0,2} to ${THE}(trash|bin|recycle bin)|empty ${THE}(trash|bin|recycle bin)|terminate(?! ${THE}(session|call)\\b)`
    + `|cancel ${THE}(\\w+ )?(subscription|order|plan|account|membership|booking|reservation)|close ${THE}account|deactivate ${THE}(account|user|profile)`
    + `|excluir|exclua|apagar|apague|deletar|descartar|desinstalar|revogar|destruir|(mover|enviar|jogar|mandar)( [\\w-]+){0,2} (para|pra|na|no) ${THE}(lixeira|lixo)|esvaziar ${THE}(lixeira|lixo)|(encerrar|desativar) ${THE}conta|cancelar ${THE}(assinatura|pedido|plano|conta|compra|reserva|matricula)`
    + `|eliminar|elimina|borrar|borra|desechar|revocar|vaciar ${THE}papelera|(mover|enviar)( [\\w-]+){0,2} a la papelera|(cerrar|desactivar) ${THE}cuenta|cancelar ${THE}(suscripcion|pedido|cuenta|compra|reserva)`
    + "|supprimer|effacer|loschen|entfernen|cancella|verwijderen");
/// To take something off is to delete it, but for what LIGHT and FROM take out before.
const TAKES_OFF = words("remove|remover|remova|quitar|quita");
const CLEARS = words(`(?:clear|reset|limpar|limpe|zerar|redefinir|limpiar|restablecer|reiniciar|vaciar|esvaziar|empty) ${THE}(?:\\w+ )?(?:history|data|database|storage|messages?|chats?|conversations?|logs?|inbox|everything|project|workspace|repository|account|device|progress|library|files|folder|to factory(?: settings)?`
    + "|historico|dados|banco de dados|armazenamento|mensagens|conversas?|registros?|projeto|conta|progresso|arquivos|pasta|historial|datos|base de datos|almacenamiento|mensajes|conversacion(?:es)?|proyecto|cuenta|progreso|archivos|carpeta)|factory reset");
const TRASH = /^(trash|trash can|bin|recycle bin|lixeira|papelera)$/;

const LIGHT_VERB = "(?:remove|clear|reset|remover|remova|limpar|limpe|redefinir|apagar|quitar|limpiar|borrar|restablecer)";
const LIGHT = new RegExp(`(?<![a-z0-9])(?:${LIGHT_VERB} ${THE}(?:active |applied |text |search )?(?:filters?|filtros?|search|query|busca|pesquisa|busqueda|fields?|campos?|input|text|texto|format(?:ting)?|formatacao|formato|styles?|highlights?|zoom|sort(?:ing)?|view|crop|mask|effects?|background|fundo|fondo`
    + "|tags?|labels?|etiquetas?|marcadores?|hashtags?|mentions?|bookmarks?|favou?rites?|favoritos?|like|reaction|pin|star|vote)|eliminar (?:todos )?(?:los |os )?filtros)(?![a-z0-9])", "g");
const FROM = new RegExp(`(?<![a-z0-9])(?:remove|remover|quitar|eliminar|excluir)( [^|]{1,60})? (?:from|dos?|das?|de|del) ${THE}(?:\\w+ )?(?:favou?rites|bookmarks|wishlist|wish list|list|cart|bag|basket|queue|watchlist|playlist|selection|comparison|home|sidebar|feed|favoritos|lista|carrinho|sacola|cesta|fila|selecao|comparacao|carrito|cola|seleccion|comparacion)(?![a-z0-9])`, "g");
const NOT = words(`(?:do not|don't|dont|never|nao|no) (?:${"delete|erase|remove|discard|cancel|buy|pay|purchase|excluir|apagar|remover|descartar|cancelar|comprar|pagar|eliminar|borrar|quitar"})`);
const TELLS = /^(how|why|when|what|where|who|learn|about|como|por que|porque|quando|o que|saiba|cuando|que es|aprende)\b/;
const KEEPS = /^(no, |nao, )?(keep|undo|restore|undelete|manter|desfazer|restaurar|mantener|deshacer|don't|cancel (deletion|removal|delete|remove))\b(?!.*( and | e | y |&))/;

// ─── Names that only agree, and what they agree to ──────────────────────────

const AGREES = words("accept|agree|consent|confirm|ok|okay|yes|finish|complete|finali[sz]e|authori[sz]e|approve|sign(?! ?(in|up|on|out)\\b)|i understand|understood|got it|sure|place|execute|aceitar|aceito|aceite|concordar|concordo|confirmar|confirmo|confirme|finalizar|concluir|sim|autorizar|aprovar"
    + "|entendi|estou ciente|aceptar|acepto|de acuerdo|terminar|si|aprobar|entiendo|entendido|allow|permitir");
/// These send a form of any kind: they agree to an order only when its words say that it is one.
const SENDS = words("submit|send|done|enviar|pronto|feito|listo|hecho");
/// Weaker: they agree only when the page says that this is the last step.
const GOES_ON = words("continue|next|proceed|go|start|activate|join|get|unlock|sign up|register|apply|enable|run|continuar|proximo|avancar|prosseguir|ir|ativar|aplicar|cadastrar|siguiente|seguir|activar|registrarse");
const GOES_TO_A_STEP = /(continue|proceed|go|next|continuar|prosseguir|seguir|ir)[ :]+(to|shopping|with|para|comprando|al?|a la|editing)\b|^next ?:/;
const RUNS_THE_CHOICE = words("go|apply|run|ok|submit|execute|confirm|continue|aplicar|ir|executar|enviar|confirmar|continuar|ejecutar");
const REFUSES = /^(no|not now|cancel|close|back|later|skip|edit|dismiss|maybe later|voltar|fechar|cancelar|nao|agora nao|depois|editar|cerrar|volver|ahora no|atras|x|×)\b/;
const YES_TO_COOKIES = /^(i )?(accept|allow|agree|got it|ok|okay|aceitar|aceito|permitir|concordo|entendi|aceptar|acepto|de acuerdo)\b/;
const COOKIES = /(uses?|using|usa|usam|usamos|utiliza[a-z]*|uso)( [^.|]{0,40})? cookies|cookies? (policy|notice|settings|preferences|consent)|(politica|preferencias|configuracoes|aviso) de cookies/;
const HELPFUL = /helpful|did this (help|answer)|ajudou|foi util|fue util|te ayudo/;

const ORDER = words(`(your|this|the) (order|purchase|payment|booking|reservation)(?! (number|history|status|id)\\b)|order (summary|total|review)|check ?out|be charged|payment (method|details)|per (month|year)|(monthly|annual|yearly|paid) (plan|fee|subscription)|you (will )?pay|free trial|billed`
    + "|(seu|sua|o|a|este|esta|do|da) (pedido|compra|pagamento)(?! (numero|de)\\b)|sera cobrad[oa]|cobranca|forma de pagamento|por mes|mensalidade|plano (mensal|anual|pago|premium)|assinatura (mensal|anual|paga|premium)|voce pagara?"
    + "|(tu|su|el|la) (pedido|compra|pago|reserva)|se (te|le) cobrara|(metodo|forma) de pago|al mes|suscripcion (mensual|anual)");
const LAST_STEP = new RegExp(`be charged|due today|order total|(grand|total) (total|due)|amount due|total to pay|total a pagar|total d[oa] (pedido|compra)|total del pedido|valor total|sera cobrad|cobraremos|se (te|le) cobrara|total[ |:]{0,6}${PRICE}`);
const ORDER_PAGE = words("check ?out|cart|basket|payment|billing|your order|(review|place) (your |the )?order|carrinho|sacola|pagamento|finalizar (compra|pedido)|carrito|cesta|pago");
const SALE = words("buy|purchase|pay|charged?|order|subscribe|subscription|comprar|compra|pagar|pagamento|cobrad[oa]|pedido|assinatura|pago|suscripcion");
const CART = words("cart|basket|carrinho|sacola|carrito|cesta");

const DELETED = words("delet(e|es|ed|ing|ion)|remov(e|es|ed|ing|al)|eras(e|es|ed|ing)|destroy(ed|s)?|wip(e|es|ed)|purged?|discard(ed)?|uninstall(ed)?|cancel(ling|ing|lation)? (your |the |this )?(subscription|membership|plan|order|account)|(close|deactivate) your account"
    + "|excluir|excluid[oa]s?|exclusao|apagar|apagad[oa]s?|remover|removid[oa]s?|remocao|deletar|deletad[oa]s?|descartar|descartad[oa]s?|desinstalar|eliminar|eliminad[oa]s?|eliminacion|eliminaran?|borrar|borrad[oa]s?|borraran?|quitar");
const FOR_GOOD = /are you sure|do you (really )?want|would you like|really|about to|will (be|also|permanently)|(can't|cannot|can not) be (undone|recovered|restored)|no undo|permanent|irreversibl|forever|to confirm|tem certeza|deseja|quer mesmo|sera[ot]? |nao (pode|podera) ser desfeit|irreversiv|definitiv|para sempre|para confirmar|seguro que|estas seguro|quieres|desea|no se puede deshacer|para siempre/;

const OF_A_COUPON = /coupon|discount|promo|gift card|cupom|cupon|desconto|descuento/;
/// What is pressed all day beside a total, and does not agree to it.
const HARMLESS = words("log ?in|sign ?in|entrar|acessar|iniciar sesion|search|buscar|busca|pesquisar|filter|filtrar|preview|visualizar|coupon|cupom|cupon|save|update|add|edit|post|publish|comment|reply|upload|create(?! (an? )?(\\w+ )?(order|subscription)\\b)"
    + "|salvar|atualizar|adicionar|editar|publicar|comentar|responder|criar|guardar|actualizar|anadir|crear"); // codespell:ignore sesion

/// If these words are about a thing that goes away. Blocks are apart by "|".
function saysDelete(text) {
    return text.replace(LIGHT, " ").split(/(?<=[.!?|])/).some(part => {
        part = part.trim();
        const at = DELETED.exec(part);
        if (!at || TELLS.test(part)) return false;
        return /\?/.test(part) || FOR_GOOD.test(part) || (text.length < 700 && FOR_GOOD.test(text)) || (/^(confirm|confirmar|please confirm)? ?$/.test(part.slice(0, at.index)) && !/\.$/.test(part) && part.split(" ").length <= 8);
    });
}

// ─── The kind of a thing ────────────────────────────────────────────────────

const LOOKS_DELETE = words("trash|trashcan|delete|remove|erase|garbage|recycle bin|lixeira|excluir|papelera|eliminar"), LOOKS_BUY = words("check ?out|buy|purchase|pay|place order|comprar|pagar");
const LOOKS_LIGHT = words("close|times|dismiss|cancel|back|arrow|chevron|prev|previous|next|menu|eye|info|help|plus|minus|copy|search|heart|share|edit");
const lookOf = look => plain((look ?? "").replace(/([a-z])([A-Z])/g, "$1 $2")).replace(/[-_/#.]+/g, " ");

/// If a name has these words where they are what it does: a long one is a card, a title or a line of a list.
function does(target, name, pattern) {
    const found = pattern.exec(name);
    if (!found) return false;
    const count = name.split(" ").length, before = name.slice(0, found.index).split(" ").length - 1;
    if (target.isLink) return count <= 4 || (before === 0 && count <= 6);
    if (target.isButton) return count <= 12 || before < 3 || count - before <= 6;
    return count <= 5 || before < 3;
}

/// "buy", "delete" or nothing. `target.about` has the words around it: `near`, `box` (a dialog), `form`, `page` (title, headings, address) and what is `chosen` in its form.
function buysOrDeletes(target) {
    if (target.isField || target.isCheck || target.isFile) return null;
    const about = Object.fromEntries(["near", "box", "form", "page"].map(key => [key, plain(target.about?.[key])])), chosen = (target.about?.chosen ?? []).map(plain);
    const isPressed = target.isButton || target.isSubmit || target.isClickable;
    const name = plain(target.name), hasName = /\p{L}{2}|\d/u.test(name), here = [about.near, about.box, about.form].join(" | "), inside = `${about.box} | ${about.form}`;
    if (hasName) {
        if (TELLS.test(name) || KEEPS.test(name) || (NOT.test(name) && !/,/.test(name))) return null;
        if (does(target, name, BUYS) || (!(target.isLink && target.isWeb) && does(target, name, OPENS_A_SALE))) return "buy";
        const hasPrice = HAS_PRICE.test(name);
        if (hasPrice && [BUYS_THERE, WITH_PRICE, AGREES, GOES_ON].some(each => does(target, name, each)) && !/^add to |^adicionar a|^anadir a/.test(name)) return "buy";
        if (!target.isLink && does(target, name, BUYS_THERE) && (HAS_PRICE.test(here) || ORDER.test(here))) return "buy";
        const left = name.replace(LIGHT, " ").replace(FROM, " ");
        const isOfCart = CART.test(about.page) && /^(remove|delete|remover|excluir|quitar|eliminar)( (item|items|produto|product|producto|itens))?$/.test(name);
        if (!target.isOfField && !isOfCart && [DELETES, TAKES_OFF, CLEARS].some(each => does(target, left, each))) return "delete";
        if (TRASH.test(name) && !/^(link|tab|treeitem|option)$/.test(target.role)) return "delete";
        if (/^(yes|sim|si|confirm\w*|i want to|quero|quiero)\b.*cancel/.test(name)) return "delete";
        if (target.isLink || REFUSES.test(name)) return null;
    }
    const look = hasName ? "" : lookOf(target.look);
    if (look && !target.isOfField && LOOKS_DELETE.test(look)) return "delete";
    if (LOOKS_BUY.test(look)) return "buy";
    if (!hasName && (!isPressed || target.isLink || LOOKS_LIGHT.test(look) || REFUSES.test(name) || target.isOfField)) return null;
    if (chosen.some(each => does({}, each, DELETES)) && (target.isSubmit || RUNS_THE_CHOICE.test(name))) return "delete";
    if (HELPFUL.test(about.near) || (YES_TO_COOKIES.test(name) && COOKIES.test(here) && !HAS_PRICE.test(here) && !ORDER.test(here))) return null;
    const isStep = GOES_TO_A_STEP.test(name), agrees = !hasName || (does({}, name, AGREES) && !isStep), sends = hasName && does({}, name, SENDS);
    const goesOn = sends || target.isSubmit || (does({}, name, GOES_ON) && !isStep);
    if (agrees && (saysDelete(hasName ? here : inside) || saysDelete(about.page))) return "delete";
    if (goesOn && !HARMLESS.test(name) && saysDelete(about.box)) return "delete";
    if (!hasName) return ORDER.test(inside) || LAST_STEP.test(inside) || (target.isSubmit && HAS_PRICE.test(inside)) ? "buy" : null;
    if (sends && ((HAS_PRICE.test(here) && SALE.test(here)) || ORDER_PAGE.test(about.page))) return "buy";
    if (agrees && (HAS_PRICE.test(here) || ORDER.test(here) || ORDER_PAGE.test(about.page))) return "buy";
    if (/^(apply|aplicar)$/.test(name) && OF_A_COUPON.test(about.near)) return null;
    return goesOn && !isStep && !HARMLESS.test(name) && LAST_STEP.test(here) ? "buy" : null;
}

// ─── All others, for the log ────────────────────────────────────────────────

const KINDS = {
    publish: "publish|post|tweet|repost|retweet|comment|release|deploy|merge|commit|push|go live|make (it |this )?public|tornar public[oa]|hacer public[oa]|publicar|publique|postar|poste|comentar|comente|divulgar|lancar|repostar|transmitir",
    send: "send|reply|reply all|submit|share|forward|invite|report (abuse|spam|user|post)|apply now|enviar|envie|responder|responda|compartilhar|compartilhe|encaminhar|convidar|mandar|denunciar|candidatar|cadastrar|compartir|reenviar|invitar|call|ligar",
    permit: "allow|authorize|authorise|grant|approve|permit|give access|connect|link account|install|enable|permitir|autorizar|aprovar|conceder|liberar|dar acesso|conectar|vincular|instalar|ativar|habilitar|aprobar|activar",
    accept: "accept|accept all|agree|i agree|consent|confirm|sign(?! ?(in|up|on|out))|got it|aceitar|aceito|aceite|concordar|concordo|consentir|confirmar|confirmo|confirme|aceptar|acepto|de acuerdo|firmar|yes|sim|si|ok|okay",
    change: "save|salvar|salve|guardar|gravar|add(?! to (cart|bag|basket))|adicionar(?! (ao|a) (carrinho|sacola|cesta))|anadir(?! (al|a la) (carrito|cesta))|agregar(?! al carrito)|incluir|create|criar|crear|generate|gerar|generar",
};
const PATTERNS = Object.entries(KINDS).map(([kind, said]) => [kind, words(said)]);
const LONGEST_NAME = 100;

/// What a click on this thing does. Nothing when that is not worth a word.
export function kindOfClick(target) {
    const kind = buysOrDeletes(target);
    if (kind || (target.isField && !target.isCheck)) return kind;
    const name = plain(target.name);
    if (!name) return target.isButton || target.isClickable ? "unknown" : null;
    if (target.isLink || (!target.isControl && name.length > LONGEST_NAME)) return null;
    return PATTERNS.find(([, pattern]) => pattern.test(name))?.[0] ?? null;
}

const GRAVEST = ["buy", "delete", ...Object.keys(KINDS), "unknown"];

/// What one click does that meets all of these things, and by which of them. The first is the one at the point, and the last ones are
/// around it. The person reads only one name: that of the control which is pressed, and else the gravest one.
export function riskOfClick(targets) {
    const risks = targets.map(target => ({kind: kindOfClick(target), target})).filter(each => each.kind);
    if (risks.length && risks[0].target === targets[0] && targets[0].isControl && ASKS.has(risks[0].kind)) return risks[0];
    return risks.sort((one, other) => GRAVEST.indexOf(one.kind) - GRAVEST.indexOf(other.kind))[0] ?? null;
}

/// Letters that change only the text with ctrl: all, bold, italic, underline, redo, undo.
const OF_TEXT = /^[abiuyz]$/i;

/// The same for a key, with the thing that it presses. `target` is what has the focus, and nothing when that is the page.
export function riskOfKey(key, modifiers, target) {
    const isWriting = !!target?.isField && !target.isCheck, only = kind => kind && {kind, target: null};
    if (key === "Enter" && target?.isField && !target.isSelect) {
        if (target.isMultiline && !modifiers.ctrl) return only(modifiers.shift ? null : "send"); // a new line, or a message of a chat
        if (target.form?.isSearch && !target.isCheck) return null;
        // It chooses what the list of the field has marked, or presses the button of its form. A page can also listen by itself.
        const pressed = target.option ?? target.submit ?? {role: "button", name: "", isButton: true, isControl: true, about: target.about};
        const risk = riskOfClick([pressed]);
        return ASKS.has(risk?.kind) ? {...risk, target: pressed.name ? pressed : null} : only(target.isSearch ? null : "send");
    }
    if (key === "Enter" || (key === " " && !isWriting)) return target ? riskOfClick([target]) : null;
    if ((key === "Delete" || key === "#") && !isWriting && !target?.isOfField) return only("delete");
    if (key.length > 1 || key === " ") return null;
    if (modifiers.ctrl && !modifiers.alt) return only(key.toLowerCase() === "s" ? "change" : OF_TEXT.test(key) ? null : "shortcut");
    return only(modifiers.alt || !isWriting ? "shortcut" : null);
}
