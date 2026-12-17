Certificates for `certificate_verifier_test.cpp` (EC P-256, valid until 2048,
private keys not kept). They copy what imap.gmail.com sends:

- `leaf.pem`: CN=mail.test, issued by the intermediate (like imap.gmail.com by WR2)
- `intermediate.pem`: issued by root A (like WR2 by GTS Root R1)
- `root-a-cross-signed.pem`: root A's key and name, issued by an old root B
  that is not trusted (like GTS Root R1 cross-signed by GlobalSign Root CA)
- `root-a.pem`: root A itself, the trusted root (like GTS Root R1 in the system bundle)
- `unrelated-root.pem`: a root that issued none of them
