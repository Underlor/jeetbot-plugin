"""A test authority and a server certificate it signed, for the fake «JeetBot» server.

The bench image runs `certificates.py <folder>` and trusts the authority it gets; tests that need a certificate nobody
trusts call make_certificates themselves.
"""
import subprocess
import sys
from pathlib import Path


def make_certificates(folder, names="DNS:localhost,DNS:link.test,DNS:second.test,IP:127.0.0.1", prefix=""):
    """A new test authority and a server certificate it signed. -> (authority.pem, server.pem, server.key)"""
    folder = Path(folder)
    ca, ca_key = folder / f"{prefix}ca.pem", folder / f"{prefix}ca.key"
    cert, key, request = folder / f"{prefix}server.pem", folder / f"{prefix}server.key", folder / f"{prefix}server.csr"
    extensions = folder / f"{prefix}server.ext"
    extensions.write_text(f"subjectAltName={names}\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n")

    def openssl(*args):
        subprocess.run(["openssl", *map(str, args)], check=True, capture_output=True)

    # ten years: the image that carries them is kept and reused. The key usage is what strict checking (Python 3.13
    # and newer) asks of an authority.
    openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "3650", "-subj", f"/CN={prefix}test authority",
            "-addext", "keyUsage=critical,keyCertSign,cRLSign", "-keyout", ca_key, "-out", ca)
    openssl("req", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=localhost", "-keyout", key, "-out", request)
    openssl("x509", "-req", "-days", "3650", "-in", request, "-CA", ca, "-CAkey", ca_key, "-set_serial", "1",
            "-extfile", extensions, "-out", cert)
    return ca, cert, key


if __name__ == "__main__":
    Path(sys.argv[1]).mkdir(parents=True, exist_ok=True)
    make_certificates(sys.argv[1])
