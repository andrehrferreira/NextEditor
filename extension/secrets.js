// What a secret looks like. page.js uses it in each frame, and frame.js for all that goes to the model. It runs before both.
globalThis.nextSecrets ??= (() => {
    const HIDDEN = "(hidden)";
    /// Keys that say by their first letters what they are.
    const KEYS = new RegExp(["-----BEGIN [A-Z ]*PRIVATE KEY-----[\\s\\S]*?(-----END [A-Z ]*PRIVATE KEY-----|$)",
        "\\b(sk|rk)[-_](live|test|proj|ant|or|svcacct)[-_][\\w-]{8,}", "\\bsk-[\\w-]{20,}", "\\bwhsec_\\w{16,}", "\\bgh[opsur]_\\w{20,}", "\\bgithub_pat_\\w{20,}", "\\bglpat-[\\w-]{15,}", "\\bxox[a-z]-[\\w-]{10,}",
        "\\b(AKIA|ASIA)[A-Z0-9]{16}\\b", "\\bAIza[\\w-]{30,}", "\\bya29\\.[\\w-]{20,}", "\\bnpm_\\w{30,}", "\\bpypi-[\\w-]{30,}", "\\bhf_\\w{20,}", "\\bSG\\.[\\w-]{16,}\\.[\\w-]{16,}", "\\beyJ[\\w-]{10,}\\.[\\w-]{10,}\\.[\\w-]*"].join("|"), "g");
    /// Words for a secret in the name of a field, or beside a long row of letters and digits.
    const NAMES = /passw|pass ?word|passwd|passphrase|\bpwd\b|senha|contrasen|\bpin\b|\bcvv|\bcvc|\bcsc\b|security.?code|codigo.?de.?(seguranca|verificacao)|card.?(number|num|no\b)|cardnumber|cc.?num|(numero|n).{0,4}(do|de|da)?.?(cartao|tarjeta)|\botp\b|\btotp\b|\bmfa\b|\b2fa\b|one.?time|verification.?code|auth.?code|codigo.?(sms|de.?acesso)|secret|api.?key|private.?key|access.?key|seed.?phrase|recovery.?(code|phrase)|token/i;
    /// Codes that are no secret. Any other field that is named a code is one, because the page says only "Code" for the one of a sign-in.
    const ORDINARY = "zip|post|postal|area|country|pais|region|state|estado|city|cidade|promo|promotion|promotional|promocional|discount|desconto|descuento|coupon|cupom|cupon|voucher|referral|indicacao|invite|convite|source|fonte|fuente|color|colour|cor|product|produto|producto|item|sku|"
        + "language|lang|idioma|currency|moeda|moneda|bar|barras|qr|error|erro|status|airport|course|curso|class|stock|project|projeto|proyecto|tax|fiscal|tracking|rastreio|rastreamento|seguimiento|booking|reservation|reserva|order|pedido|customer|cliente|department|departamento|swift|iata|ncm|cfop|cnae|iso"; // codespell:ignore erro,cliente
    const CODE = /\b(code|codigo|cod)\b/, NO_SECRET = new RegExp(`\\b(${ORDINARY})\\W{0,3}(code|cod)\\b|\\b(codigo|cod)\\W{0,3}((do|da|de|del|dos|das|de la)\\W+)?(${ORDINARY})\\b|search|busca|pesquis`);

    /// Names of the fields of a card. "Card" alone is one, and not as a part of another name, such as "Card title".
    const CARD = new RegExp("\\b(credit|debit|payment|bank).?card|\\bcart(ao|oes) (de )?(credito|debito)|\\btarjetas? (de )?(credito|debito)|kreditkarte|kartennummer|\\bcarte (bancaire|de credit)|\\bnumero de (la )?carte\\b|\\bcarta di credito|\\bnumero (della )?carta\\b|"
        + "\\bcard.?(holder|exp|valid|security|digits)|\\bcc.?(no|exp|name|month|year)\\b|\\b(validade|vencimento|vencimiento|titular) (do|de la|del) (cartao|tarjeta)|\\bmm ?/ ?(yy|aa|jj)"); // codespell:ignore validade
    const CARD_ALONE = /^\W*((the|your|my|new|o|seu|su|la|tu) )?(card|cartao|tarjeta|cc)( ?\d)?\W*$/;
    const SEARCH = /(?<!re)search|busca|pesquis|filt(er|r)/;
    /// Long numbers that are of no card.
    const OTHER_NUMBER = /\b(cnpj|cpf|phone|telefone|telefono|celular|mobile|whatsapp|tel|ean|gtin|upc|isbn|imei|barcode|barras|tracking|rastreio|rastreamento|seguimiento)\b/;

    const plain = text => (text ?? "").normalize("NFD").replace(/[\u0300-\u036f]/g, "");
    /// cardCvv, OTPCode and pin_1 as words, after the name as it is written.
    const words = name => {
        const flat = plain(name);
        return `${flat} | ${flat.replace(/([a-z0-9])([A-Z])/g, "$1 $2").replace(/([A-Z])([A-Z][a-z])/g, "$1 $2").replace(/([a-z])(\d)/gi, "$1 $2").replace(/[_-]/g, " ")}`.toLowerCase();
    };
    return {
        HIDDEN,
        hide: text => text.replace(KEYS, HIDDEN),
        isName: text => NAMES.test(plain(text)),
        /// If a text is as long as the number of a card, and nothing else.
        isCardNumber: text => /^\s*(\d[ -]?){12,18}\d\s*$/.test(text ?? ""),
        /// If the names that a field has are those of a secret one, or what is in it is the number of a card.
        isField(names, isLine, value) {
            const each = names.map(words), all = each.join(" | ");
            if (NAMES.test(all) || (isLine && CODE.test(all) && !NO_SECRET.test(all))) return true;
            if (SEARCH.test(all)) return false;
            return (isLine && (CARD.test(all) || each.some(name => name.split(" | ").some(part => CARD_ALONE.test(part))))) || (this.isCardNumber(value) && !OTHER_NUMBER.test(all));
        },
    };
})();
