Trust anchors for online/https.c (Brawl Online's Ranked reports over HTTPS). Each file is a root
certificate in DER; online/tools/tls_anchors.py turns them into online/https_anchors.h. All are
ECDSA P-384, so https.c links no RSA code. Fetched and checked on 2026-12-22.

isrg-root-ye.der        https://letsencrypt.org/certs/gen-y/root-ye.der
                        SHA-256 E14FFCAD5B0025731006CAA43A121A22D8E9700F4FB9CF852F02A708AA5D5666
                        Its key equals the key of the "Root YE" certificate brawlonline.net serves
                        (cross-signed by ISRG Root X2), which verifies under the X2 certificate the
                        server also serves, which verifies under ISRG Root X1 from Windows' root store.
isrg-root-x2.der        https://letsencrypt.org/certs/isrg-root-x2.der
                        SHA-256 69729B8E15A86EFC177A57AFB7171DFC64ADD28C2FCA8CF1507E34453CCB1470
                        Its key equals the key of the X1-signed X2 certificate the server serves.
gts-root-r4.der         https://pki.goog/repo/certs/gtsr4.der
                        SHA-256 349DFA4058C5E263123B398AE795573C4E1313C83FE68F93556CD5E8031B3C7D
                        (Google's published fingerprint)
sslcom-tls-ecc-root-2022.der, sslcom-root-ecc.der, usertrust-ecc.der
                        exported from Windows' LocalMachine\Root store (thumbprints
                        9F5FD91A546DF50C71F0EE7ABD1749988473E239, C3197C3924E654AF1BC4AB20957AE2C30E13026A,
                        D1CBCA5DB2D52A7F693B674DE5F05A1D0C957DF0)

Why these: Let's Encrypt issues brawlonline.net's certificate today (YE1 under Root YE); the zone
has no CAA record, so Cloudflare may renew from Google Trust Services, SSL.com or Sectigo instead.
To add a root: put its DER here, run python -I online/tools/tls_anchors.py, rebuild, and ship.
